/* SPDX-License-Identifier: MIT */
/*
 * PearlAudio.driver: AudioServerPlugIn presenting the D22/iPhone physical
 * devices expected by Apple's VirtualAudio.plugin:
 *   - "Speaker" (2ch output -> /dev/redwood-audio, 2ch silent input, volume control)
 *   - "Hawking" (1ch silent input, mandatory 'vhaw' companion for speaker route)
 *   - "Codec"   (1ch silent input, 'imic' data source control)
 */
#include "hal.h"
#include "core.h"

#include <errno.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum {
    kPlugIn = kAudioObjectPlugInObject,
    kSpeaker = 2,
    kSpeakerOut = 3,
    kSpeakerIn = 4,
    kHawking = 5,
    kHawkingIn = 6,
    kCodec = 7,
    kCodecIn = 8,
    kSpeakerVol = 9,
    kCodecSrc = 10,
    kActuator = 11,
    kActuatorOut = 12,
    kObjectLast = kActuatorOut,
};

#define DEVICE_NODE "/dev/redwood-audio"
#define ACTUATOR_NODE "/dev/pearl-haptic"
#define WRITE_FRAMES 512U
#define BUF_FRAMES_MIN 64U
#define BUF_FRAMES_MAX 4096U
#define VOLUME_RANGE_DB 48.0f

struct pearl_dev {
    AudioObjectID id;
    CFStringRef uid;
    AudioObjectID out_stream;
    AudioObjectID in_stream;
    UInt32 out_ch;
    UInt32 in_ch;
    UInt32 buf_frames;
    UInt32 running;
    struct pearl_hal_clock clock;
};

static struct pearl_dev devs[] = {
    { kSpeaker,  NULL, kSpeakerOut,  kSpeakerIn, PEARL_HAL_CHANNELS, 2U, WRITE_FRAMES, 0, {0} },
    { kHawking,  NULL, 0,            kHawkingIn, 0,                  1U, WRITE_FRAMES, 0, {0} },
    { kCodec,    NULL, 0,            kCodecIn,   0,                  1U, WRITE_FRAMES, 0, {0} },
    { kActuator, NULL, kActuatorOut, 0,          1U,                 0,  WRITE_FRAMES, 0, {0} },
};
#define NUM_DEVS (sizeof(devs) / sizeof(devs[0]))

static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
static AudioServerPlugInHostRef host_ref;
static UInt32 refcount = 1;
static struct pearl_hal_ring ring;
static _Atomic int writer_run;
static pthread_t writer;
static int writer_started;
static _Atomic int act_writer_run;
static _Atomic uint32_t act_active_frames;
static _Atomic uint32_t act_peak_q15;
static pthread_t act_writer;
static int act_writer_started;
static Float32 speaker_volume = 1.0f;
static Boolean stream_inactive[kObjectLast + 1];
static unsigned log_budget = 600;

static void say(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    if (!log_budget) return;
    log_budget--;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    line[n++] = '\n';
    int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_CLOEXEC);
    if (fd >= 0) { (void)write(fd, "PearlAudio: ", 12); (void)write(fd, line, (size_t)n); close(fd); }
    int lf = open("/private/var/tmp/PearlAudio.log", O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lf >= 0) { (void)write(lf, "PearlAudio: ", 12); (void)write(lf, line, (size_t)n); close(lf); }
}

static void fourcc(UInt32 v, char out[5])
{
    for (int i = 0; i < 4; i++) { char c = (char)(v >> (24 - 8 * i)); out[i] = c >= 32 && c < 127 ? c : '?'; }
    out[4] = 0;
}

static struct pearl_dev *dev_of(AudioObjectID o)
{
    for (unsigned i = 0; i < NUM_DEVS; i++)
        if (o == devs[i].id || (o != 0 && (o == devs[i].out_stream || o == devs[i].in_stream)))
            return &devs[i];
    return NULL;
}
static int is_device(AudioObjectID o) { struct pearl_dev *d = dev_of(o); return d != NULL && o == d->id; }
static int is_stream(AudioObjectID o) { struct pearl_dev *d = dev_of(o); return d != NULL && o != d->id; }
static int is_control(AudioObjectID o) { return o == kSpeakerVol || o == kCodecSrc; }
static Float32 scalar_to_db(Float32 s) { if (s < 0.0f) s = 0.0f; if (s > 1.0f) s = 1.0f; return -VOLUME_RANGE_DB * (1.0f - s); }
static Float32 db_to_scalar(Float32 db) { Float32 s = 1.0f + db / VOLUME_RANGE_DB; return s < 0.0f ? 0.0f : s > 1.0f ? 1.0f : s; }

static void trace(const char *what, AudioObjectID o, const AudioObjectPropertyAddress *a, int known)
{
    static struct { AudioObjectID o; UInt32 sel; UInt32 scope; } seen[256];
    static unsigned count;
    if (!a) return;
    pthread_mutex_lock(&state_lock);
    for (unsigned i = 0; i < count; i++) {
        if (seen[i].o == o && seen[i].sel == a->mSelector && seen[i].scope == a->mScope) {
            pthread_mutex_unlock(&state_lock);
            return;
        }
    }
    if (count < sizeof(seen) / sizeof(seen[0])) {
        seen[count].o = o; seen[count].sel = a->mSelector; seen[count].scope = a->mScope; count++;
    }
    pthread_mutex_unlock(&state_lock);
    if (known) return;
    char sel[5], scope[5];
    fourcc(a->mSelector, sel); fourcc(a->mScope, scope);
    say("%s obj=%u sel=%s scope=%s el=%u UNKNOWN", what, (unsigned)o, sel, scope, (unsigned)a->mElement);
}

static AudioStreamBasicDescription stream_format(UInt32 channels)
{
    AudioStreamBasicDescription f;
    memset(&f, 0, sizeof(f));
    f.mSampleRate = PEARL_HAL_RATE;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagsNativeEndian | kAudioFormatFlagIsPacked;
    f.mBytesPerPacket = channels * 4U;
    f.mFramesPerPacket = 1;
    f.mBytesPerFrame = channels * 4U;
    f.mChannelsPerFrame = channels;
    f.mBitsPerChannel = 32;
    return f;
}

static UInt32 stream_channels(AudioObjectID s)
{
    struct pearl_dev *d = dev_of(s);
    return !d ? 0 : (s == d->out_stream ? d->out_ch : d->in_ch);
}

static void *writer_main(void *unused)
{
    (void)unused;
    static int16_t pcm[WRITE_FRAMES * PEARL_HAL_CHANNELS];
    unsigned long long written = 0;
    int peak_l = 0, peak_r = 0;
    int fd = open(DEVICE_NODE, O_WRONLY | O_CLOEXEC);
    if (fd < 0) say("open %s failed errno=%d", DEVICE_NODE, errno);
    else say("writer opened %s", DEVICE_NODE);
    while (atomic_load(&writer_run)) {
        uint32_t n = pearl_hal_ring_pop(&ring, pcm, WRITE_FRAMES);
        if (!n) { usleep(4000); continue; }
        if (fd < 0) { fd = open(DEVICE_NODE, O_WRONLY | O_CLOEXEC); if (fd < 0) continue; }
        for (uint32_t i = 0; i < n; i++) {
            int vl = pcm[2U * i]; if (vl < 0) vl = -vl; if (vl > peak_l) peak_l = vl;
            int vr = pcm[2U * i + 1U]; if (vr < 0) vr = -vr; if (vr > peak_r) peak_r = vr;
        }
        const uint8_t *p = (const uint8_t *)pcm;
        size_t left = (size_t)n * PEARL_HAL_CHANNELS * sizeof(int16_t);
        while (left && atomic_load(&writer_run)) {
            ssize_t r = write(fd, p, left);
            if (r > 0) { p += r; left -= (size_t)r; continue; }
            if (r < 0 && errno == EINTR) continue;
            say("write failed errno=%d", errno);
            close(fd); fd = -1; usleep(20000); break;
        }
        if (!left) {
            if (written == 0) say("first write %u frames", (unsigned)n);
            written += n;
        }
    }
    if (fd >= 0) close(fd);
    say("writer stopped frames=%llu drops=%llu peak_l=%d peak_r=%d", written, (unsigned long long)atomic_load(&ring.dropped), peak_l, peak_r);
    return NULL;
}
static void actuator_send(int *fdp, uint8_t mode, uint8_t gain, uint8_t dur_10ms)
{
    uint8_t pkt[4] = { 0xA5U, mode, gain, dur_10ms };
    if (*fdp < 0) { *fdp = open(ACTUATOR_NODE, O_WRONLY | O_CLOEXEC); if (*fdp < 0) return; }
    ssize_t got = write(*fdp, pkt, sizeof(pkt));
    if (got != (ssize_t)sizeof(pkt)) { say("actuator write %zd/%zu errno=%d", got, sizeof(pkt), errno); close(*fdp); *fdp = -1; }
}

static void *actuator_main(void *unused)
{
    (void)unused;
    int fd = open(ACTUATOR_NODE, O_WRONLY | O_CLOEXEC);
    if (fd < 0) say("open %s failed errno=%d", ACTUATOR_NODE, errno);
    else say("actuator opened %s", ACTUATOR_NODE);
    unsigned in_burst = 0, burst_ms = 0, since_cont_ms = 0, silent_ms = 0, bursts = 0;
    while (atomic_load(&act_writer_run)) {
        uint32_t active = atomic_exchange_explicit(&act_active_frames, 0, memory_order_acq_rel);
        uint32_t peak = atomic_exchange_explicit(&act_peak_q15, 0, memory_order_acq_rel);
        if (active) {
            unsigned g = 0x20U + (peak * 0x4cU) / 32767U;
            if (g > 0x6cU) g = 0x6cU;
            silent_ms = 0;
            if (!in_burst) {
                actuator_send(&fd, 1U, (uint8_t)g, 3U);
                if (!bursts) say("first actuator burst peak=%u gain=0x%02x", (unsigned)peak, g);
                bursts++; in_burst = 1; burst_ms = 8; since_cont_ms = 0;
            } else {
                burst_ms += 8; since_cont_ms += 8;
                if (in_burst == 1 && burst_ms >= 80) { actuator_send(&fd, 2U, (uint8_t)g, 12U); in_burst = 2; since_cont_ms = 0; }
                else if (in_burst == 2 && since_cont_ms >= 40) { actuator_send(&fd, 2U, (uint8_t)g, 12U); since_cont_ms = 0; }
            }
        } else if (in_burst) {
            silent_ms += 8;
            if (silent_ms >= 16) {
                if (in_burst == 2) actuator_send(&fd, 0U, 0U, 0U);
                in_burst = 0; burst_ms = 0; since_cont_ms = 0; silent_ms = 0;
            }
        }
        if (atomic_load(&act_writer_run)) usleep(8000);
    }
    if (in_burst) actuator_send(&fd, 0U, 0U, 0U);
    if (fd >= 0) close(fd);
    say("actuator stopped bursts=%u", bursts);
    return NULL;
}

static AudioServerPlugInDriverInterface vtable;
static AudioServerPlugInDriverInterface *vtable_ptr = &vtable;
static AudioServerPlugInDriverRef driver_ref = &vtable_ptr;

static HRESULT QueryInterface(void *self, REFIID iid, LPVOID *out)
{
    if (!out) return E_POINTER;
    CFUUIDRef want = CFUUIDCreateFromUUIDBytes(NULL, iid);
    HRESULT r = E_NOINTERFACE;
    if (want && (CFEqual(want, IUnknownUUID) || CFEqual(want, kAudioServerPlugInDriverInterfaceUUID))) {
        pthread_mutex_lock(&state_lock); refcount++; pthread_mutex_unlock(&state_lock);
        *out = self; r = S_OK;
    } else { *out = NULL; }
    if (want) CFRelease(want);
    return r;
}
static ULONG AddRef(void *self) { (void)self; pthread_mutex_lock(&state_lock); ULONG r = ++refcount; pthread_mutex_unlock(&state_lock); return r; }
static ULONG Release(void *self) { (void)self; pthread_mutex_lock(&state_lock); if (refcount) refcount--; ULONG r = refcount; pthread_mutex_unlock(&state_lock); return r; }

static OSStatus Initialize(AudioServerPlugInDriverRef d, AudioServerPlugInHostRef h)
{
    if (d != driver_ref) return kAudioHardwareBadObjectError;
    host_ref = h;
    devs[0].uid = CFSTR("Speaker");
    devs[1].uid = CFSTR("Hawking");
    devs[2].uid = CFSTR("Codec");
    devs[3].uid = CFSTR("Actuator");
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    double ticks_per_period = 1e9 * ((double)tb.denom / (double)tb.numer) *
                              (double)PEARL_HAL_PERIOD_FRAMES / (double)PEARL_HAL_RATE;
    for (unsigned i = 0; i < NUM_DEVS; i++) devs[i].clock.ticks_per_period = ticks_per_period;
    say("initialized (VA mode: Speaker+Hawking+Codec+Actuator) pid=%d node=%s haptic=%s", getpid(),
        access(DEVICE_NODE, W_OK) == 0 ? "writable" : "missing",
        access(ACTUATOR_NODE, W_OK) == 0 ? "writable" : "missing");
    return kAudioHardwareNoError;
}
static OSStatus CreateDevice(AudioServerPlugInDriverRef d, CFDictionaryRef a, const AudioServerPlugInClientInfo *c, AudioObjectID *o) { (void)d;(void)a;(void)c;(void)o; return kAudioHardwareUnsupportedOperationError; }
static OSStatus DestroyDevice(AudioServerPlugInDriverRef d, AudioObjectID o) { (void)d;(void)o; return kAudioHardwareUnsupportedOperationError; }
static OSStatus AddDeviceClient(AudioServerPlugInDriverRef d, AudioObjectID o, const AudioServerPlugInClientInfo *c) {
    (void)d; say("AddDeviceClient obj=%u client=%u pid=%d", (unsigned)o, c?(unsigned)c->mClientID:0U, c?(int)c->mProcessID:-1);
    return is_device(o) ? kAudioHardwareNoError : kAudioHardwareBadObjectError;
}
static OSStatus RemoveDeviceClient(AudioServerPlugInDriverRef d, AudioObjectID o, const AudioServerPlugInClientInfo *c) {
    (void)d; say("RemoveDeviceClient obj=%u client=%u", (unsigned)o, c?(unsigned)c->mClientID:0U);
    return is_device(o) ? kAudioHardwareNoError : kAudioHardwareBadObjectError;
}
static OSStatus PerformConfig(AudioServerPlugInDriverRef d, AudioObjectID o, UInt64 a, void *i) { (void)d;(void)o;(void)a;(void)i; return kAudioHardwareNoError; }
static OSStatus AbortConfig(AudioServerPlugInDriverRef d, AudioObjectID o, UInt64 a, void *i) { (void)d;(void)o;(void)a;(void)i; return kAudioHardwareNoError; }

#define CF(x) ((UInt32)sizeof(CFStringRef) + (x) * 0U)

static UInt32 device_list_ids(const struct pearl_dev *d, UInt32 sel, UInt32 scope, AudioObjectID out_ids[4])
{
    UInt32 n = 0;
    if (sel == kAudioObjectPropertyControlList) {
        if (d->id == kSpeaker && scope != kAudioObjectPropertyScopeInput) out_ids[n++] = kSpeakerVol;
        if (d->id == kCodec && scope != kAudioObjectPropertyScopeOutput) out_ids[n++] = kCodecSrc;
        return n;
    }
    if (scope != kAudioObjectPropertyScopeInput && d->out_stream) out_ids[n++] = d->out_stream;
    if (scope != kAudioObjectPropertyScopeOutput && d->in_stream) out_ids[n++] = d->in_stream;
    if (sel == kAudioObjectPropertyOwnedObjects) {
        if (d->id == kSpeaker && scope != kAudioObjectPropertyScopeInput) out_ids[n++] = kSpeakerVol;
        if (d->id == kCodec && scope != kAudioObjectPropertyScopeOutput) out_ids[n++] = kCodecSrc;
    }
    return n;
}

static UInt32 property_size(AudioObjectID o, const AudioObjectPropertyAddress *a)
{
    UInt32 sel = a->mSelector, scope = a->mScope;
    if (o == kSpeakerVol) {
        switch (sel) {
        case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass:
        case kAudioObjectPropertyOwner: case kAudioControlPropertyScope:
        case kAudioControlPropertyElement: return sizeof(UInt32);
        case kAudioObjectPropertyOwnedObjects: return 0;
        case kAudioLevelControlPropertyScalarValue: case kAudioLevelControlPropertyDecibelValue:
        case kAudioLevelControlPropertyConvertScalarToDecibels:
        case kAudioLevelControlPropertyConvertDecibelsToScalar: return sizeof(Float32);
        case kAudioLevelControlPropertyDecibelRange: return sizeof(AudioValueRange);
        }
        return UINT32_MAX;
    }
    if (o == kCodecSrc) {
        switch (sel) {
        case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass:
        case kAudioObjectPropertyOwner: case kAudioControlPropertyScope:
        case kAudioControlPropertyElement: case kAudioSelectorControlPropertyCurrentItem:
        case kAudioSelectorControlPropertyAvailableItems: return sizeof(UInt32);
        case kAudioObjectPropertyOwnedObjects: return 0;
        case kAudioSelectorControlPropertyItemName: return CF(0);
        }
        return UINT32_MAX;
    }
    switch (sel) {
    case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass:
    case kAudioObjectPropertyOwner: return sizeof(AudioClassID);
    case kAudioObjectPropertyManufacturer: return CF(0);
    }
    if (o == kPlugIn) {
        switch (sel) {
        case kAudioObjectPropertyOwnedObjects: case kAudioPlugInPropertyDeviceList:
            return (UInt32)(NUM_DEVS * sizeof(AudioObjectID));
        case kAudioPlugInPropertyBoxList: return 0;
        case kAudioPlugInPropertyTranslateUIDToBox:
        case kAudioPlugInPropertyTranslateUIDToDevice: return sizeof(AudioObjectID);
        case kAudioPlugInPropertyResourceBundle: return CF(0);
        }
    } else if (is_device(o)) {
        struct pearl_dev *d = dev_of(o);
        AudioObjectID tmp[4];
        switch (sel) {
        case kAudioObjectPropertyName: case kAudioDevicePropertyDeviceUID:
        case kAudioDevicePropertyModelUID: return CF(0);
        case kAudioObjectPropertyOwnedObjects: case kAudioDevicePropertyStreams:
        case kAudioObjectPropertyControlList: return device_list_ids(d, sel, scope, tmp) * sizeof(AudioObjectID);
        case kAudioDevicePropertyRelatedDevices: return sizeof(AudioObjectID);
        case kAudioDevicePropertyTransportType: case kAudioDevicePropertyClockDomain:
        case kAudioDevicePropertyDeviceIsAlive: case kAudioDevicePropertyDeviceIsRunning:
        case kAudioDevicePropertyDeviceCanBeDefaultDevice:
        case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
        case kAudioDevicePropertyLatency: case kAudioDevicePropertySafetyOffset:
        case kAudioDevicePropertyIsHidden: case kAudioDevicePropertyZeroTimeStampPeriod:
        case kAudioDevicePropertyClockIsStable: case kAudioDevicePropertyBufferFrameSize: return sizeof(UInt32);
        case kAudioDevicePropertyNominalSampleRate: return sizeof(Float64);
        case kAudioDevicePropertyAvailableNominalSampleRates:
        case kAudioDevicePropertyBufferFrameSizeRange: return sizeof(AudioValueRange);
        case kAudioDevicePropertyPreferredChannelsForStereo: return 2 * sizeof(UInt32);
        case kAudioDevicePropertyPreferredChannelLayout: {
            UInt32 ch = (scope == kAudioObjectPropertyScopeInput) ? d->in_ch : (d->out_ch ? d->out_ch : d->in_ch);
            return ch ? (UInt32)(offsetof(AudioChannelLayout, mChannelDescriptions) + ch * sizeof(AudioChannelDescription)) : UINT32_MAX;
        }
        }
    } else if (is_stream(o)) {
        switch (sel) {
        case kAudioObjectPropertyName: return CF(0);
        case kAudioObjectPropertyOwnedObjects: return 0;
        case kAudioStreamPropertyIsActive: case kAudioStreamPropertyDirection:
        case kAudioStreamPropertyTerminalType: case kAudioStreamPropertyStartingChannel:
        case kAudioStreamPropertyLatency: return sizeof(UInt32);
        case kAudioStreamPropertyVirtualFormat: case kAudioStreamPropertyPhysicalFormat: return sizeof(AudioStreamBasicDescription);
        case kAudioStreamPropertyAvailableVirtualFormats:
        case kAudioStreamPropertyAvailablePhysicalFormats: return sizeof(PearlStreamRangedDescription);
        }
    }
    return UINT32_MAX;
}

static Boolean HasProperty(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress *a)
{
    (void)p;
    if (d != driver_ref || !a) return false;
    int valid = (o == kPlugIn || is_device(o) || is_stream(o) || is_control(o));
    int known = valid && property_size(o, a) != UINT32_MAX;
    trace("has", o, a, known);
    return known;
}

static OSStatus GetPropertyDataSize(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p,
                                    const AudioObjectPropertyAddress *a, UInt32 qs, const void *q, UInt32 *size)
{
    (void)qs; (void)q;
    if (!HasProperty(d, o, p, a)) return kAudioHardwareUnknownPropertyError;
    *size = property_size(o, a);
    return kAudioHardwareNoError;
}

#define PUT(type, value) do { if (in < sizeof(type)) return kAudioHardwareBadPropertySizeError; \
    *(type *)out = (value); *used = sizeof(type); return kAudioHardwareNoError; } while (0)

static OSStatus GetPropertyData(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p,
                                const AudioObjectPropertyAddress *a, UInt32 qs, const void *q,
                                UInt32 in, UInt32 *used, void *out)
{
    if (!HasProperty(d, o, p, a)) return kAudioHardwareUnknownPropertyError;
    UInt32 sel = a->mSelector, need = property_size(o, a);
    *used = 0;
    if (need == 0) return kAudioHardwareNoError;
    if (o == kSpeakerVol) {
        switch (sel) {
        case kAudioObjectPropertyBaseClass: PUT(AudioClassID, kAudioLevelControlClassID);
        case kAudioObjectPropertyClass: PUT(AudioClassID, kAudioVolumeControlClassID);
        case kAudioObjectPropertyOwner: PUT(AudioObjectID, kSpeaker);
        case kAudioControlPropertyScope: PUT(UInt32, kAudioObjectPropertyScopeOutput);
        case kAudioControlPropertyElement: PUT(UInt32, 0);
        case kAudioLevelControlPropertyScalarValue: PUT(Float32, speaker_volume);
        case kAudioLevelControlPropertyDecibelValue: PUT(Float32, scalar_to_db(speaker_volume));
        case kAudioLevelControlPropertyDecibelRange: { AudioValueRange r = { -(Float64)VOLUME_RANGE_DB, 0.0 }; PUT(AudioValueRange, r); }
        case kAudioLevelControlPropertyConvertScalarToDecibels:
            if (in < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
            *(Float32 *)out = scalar_to_db(*(Float32 *)out); *used = sizeof(Float32); return kAudioHardwareNoError;
        case kAudioLevelControlPropertyConvertDecibelsToScalar:
            if (in < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
            *(Float32 *)out = db_to_scalar(*(Float32 *)out); *used = sizeof(Float32); return kAudioHardwareNoError;
        }
        return kAudioHardwareUnknownPropertyError;
    }
    if (o == kCodecSrc) {
        switch (sel) {
        case kAudioObjectPropertyBaseClass: PUT(AudioClassID, kAudioSelectorControlClassID);
        case kAudioObjectPropertyClass: PUT(AudioClassID, kAudioDataSourceControlClassID);
        case kAudioObjectPropertyOwner: PUT(AudioObjectID, kCodec);
        case kAudioControlPropertyScope: PUT(UInt32, kAudioObjectPropertyScopeInput);
        case kAudioControlPropertyElement: PUT(UInt32, 0);
        case kAudioSelectorControlPropertyCurrentItem:
        case kAudioSelectorControlPropertyAvailableItems: PUT(UInt32, kPearlMicSourceInternal);
        case kAudioSelectorControlPropertyItemName: {
            CFStringRef s = (qs == sizeof(UInt32) && q && *(const UInt32 *)q == kPearlMicSourceInternal) ? CFSTR("Bottom") : CFSTR("");
            CFRetain(s); PUT(CFStringRef, s);
        }
        }
        return kAudioHardwareUnknownPropertyError;
    }
    struct pearl_dev *dev = dev_of(o);
    switch (sel) {
    case kAudioObjectPropertyBaseClass: PUT(AudioClassID, kAudioObjectClassID);
    case kAudioObjectPropertyClass: PUT(AudioClassID, o == kPlugIn ? kAudioPlugInClassID : is_device(o) ? kAudioDeviceClassID : kAudioStreamClassID);
    case kAudioObjectPropertyOwner: PUT(AudioObjectID, o == kPlugIn ? kAudioObjectUnknown : is_device(o) ? kPlugIn : dev->id);
    case kAudioObjectPropertyManufacturer: { CFStringRef s = CFSTR("Pearl-XNU"); CFRetain(s); PUT(CFStringRef, s); }
    case kAudioPlugInPropertyResourceBundle: { CFStringRef s = CFSTR(""); CFRetain(s); PUT(CFStringRef, s); }
    case kAudioPlugInPropertyTranslateUIDToBox: PUT(AudioObjectID, kAudioObjectUnknown);
    case kAudioPlugInPropertyTranslateUIDToDevice: {
        AudioObjectID id = kAudioObjectUnknown;
        if (qs == sizeof(CFStringRef) && q && *(CFStringRef const *)q)
            for (unsigned i = 0; i < NUM_DEVS; i++)
                if (devs[i].uid && CFEqual(*(CFStringRef const *)q, devs[i].uid)) { id = devs[i].id; break; }
        PUT(AudioObjectID, id);
    }
    }
    if (o == kPlugIn) {
        UInt32 max_n = in / sizeof(AudioObjectID);
        if (max_n > NUM_DEVS) max_n = (UInt32)NUM_DEVS;
        for (UInt32 i = 0; i < max_n; i++) ((AudioObjectID *)out)[i] = devs[i].id;
        *used = max_n * sizeof(AudioObjectID);
        return kAudioHardwareNoError;
    }
    if (is_device(o)) {
        switch (sel) {
        case kAudioObjectPropertyName:
        case kAudioDevicePropertyDeviceUID:
        case kAudioDevicePropertyModelUID:
            CFRetain(dev->uid); PUT(CFStringRef, dev->uid);
        case kAudioObjectPropertyOwnedObjects:
        case kAudioDevicePropertyStreams:
        case kAudioObjectPropertyControlList: {
            AudioObjectID ids[4];
            UInt32 n = device_list_ids(dev, sel, a->mScope, ids);
            UInt32 max_n = in / sizeof(AudioObjectID);
            if (max_n > n) max_n = n;
            memcpy(out, ids, max_n * sizeof(AudioObjectID));
            *used = max_n * sizeof(AudioObjectID);
            return kAudioHardwareNoError;
        }
        case kAudioDevicePropertyRelatedDevices: PUT(AudioObjectID, dev->id);
        case kAudioDevicePropertyTransportType: PUT(UInt32, kAudioDeviceTransportTypeBuiltIn);
        case kAudioDevicePropertyClockDomain: PUT(UInt32, 0);
        case kAudioDevicePropertyDeviceIsAlive: PUT(UInt32, 1);
        case kAudioDevicePropertyDeviceIsRunning: PUT(UInt32, dev->running);
        case kAudioDevicePropertyDeviceCanBeDefaultDevice:
        case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
            PUT(UInt32, (dev->id == kSpeaker && a->mScope != kAudioObjectPropertyScopeInput) ? 1U : 0U);
        case kAudioDevicePropertyLatency:
        case kAudioDevicePropertySafetyOffset:
        case kAudioDevicePropertyIsHidden: PUT(UInt32, 0);
        case kAudioDevicePropertyClockIsStable: PUT(UInt32, 1);
        case kAudioDevicePropertyZeroTimeStampPeriod: PUT(UInt32, PEARL_HAL_PERIOD_FRAMES);
        case kAudioDevicePropertyBufferFrameSize: PUT(UInt32, dev->buf_frames);
        case kAudioDevicePropertyNominalSampleRate: PUT(Float64, PEARL_HAL_RATE);
        case kAudioDevicePropertyAvailableNominalSampleRates: { AudioValueRange r = { PEARL_HAL_RATE, PEARL_HAL_RATE }; PUT(AudioValueRange, r); }
        case kAudioDevicePropertyBufferFrameSizeRange: { AudioValueRange r = { BUF_FRAMES_MIN, BUF_FRAMES_MAX }; PUT(AudioValueRange, r); }
        case kAudioDevicePropertyPreferredChannelsForStereo: {
            if (in < 2 * sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
            UInt32 ch = (a->mScope == kAudioObjectPropertyScopeInput) ? dev->in_ch : (dev->out_ch ? dev->out_ch : dev->in_ch);
            ((UInt32 *)out)[0] = 1; ((UInt32 *)out)[1] = ch >= 2 ? 2 : 1;
            *used = 2 * sizeof(UInt32); return kAudioHardwareNoError;
        }
        case kAudioDevicePropertyPreferredChannelLayout: {
            if (in < need) return kAudioHardwareBadPropertySizeError;
            UInt32 ch = (a->mScope == kAudioObjectPropertyScopeInput) ? dev->in_ch : (dev->out_ch ? dev->out_ch : dev->in_ch);
            AudioChannelLayout *l = (AudioChannelLayout *)out;
            memset(l, 0, need);
            l->mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions;
            l->mNumberChannelDescriptions = ch;
            for (UInt32 i = 0; i < ch; i++)
                l->mChannelDescriptions[i].mChannelLabel = (ch == 1) ? kAudioChannelLabel_Mono : (i == 0 ? kAudioChannelLabel_Left : kAudioChannelLabel_Right);
            *used = need; return kAudioHardwareNoError;
        }
        }
        return kAudioHardwareUnknownPropertyError;
    }
    if (is_stream(o)) {
        int is_out = (o == dev->out_stream);
        UInt32 ch = stream_channels(o);
        switch (sel) {
        case kAudioObjectPropertyName: { CFStringRef s = (o == kActuatorOut) ? CFSTR("Actuator Out") : is_out ? CFSTR("Speaker Out") : CFSTR("Mic In"); CFRetain(s); PUT(CFStringRef, s); }
        case kAudioStreamPropertyIsActive: PUT(UInt32, stream_inactive[o] ? 0U : 1U);
        case kAudioStreamPropertyDirection: PUT(UInt32, is_out ? 0U : 1U);
        case kAudioStreamPropertyTerminalType: PUT(UInt32, is_out ? kAudioStreamTerminalTypeSpeaker : kAudioStreamTerminalTypeMicrophone);
        case kAudioStreamPropertyStartingChannel: PUT(UInt32, 1);
        case kAudioStreamPropertyLatency: PUT(UInt32, 0);
        case kAudioStreamPropertyVirtualFormat:
        case kAudioStreamPropertyPhysicalFormat: PUT(AudioStreamBasicDescription, stream_format(ch));
        case kAudioStreamPropertyAvailableVirtualFormats:
        case kAudioStreamPropertyAvailablePhysicalFormats: {
            PearlStreamRangedDescription r = { stream_format(ch), { PEARL_HAL_RATE, PEARL_HAL_RATE } };
            PUT(PearlStreamRangedDescription, r);
        }
        }
    }
    return kAudioHardwareUnknownPropertyError;
}

static OSStatus IsPropertySettable(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p,
                                   const AudioObjectPropertyAddress *a, Boolean *settable)
{
    if (!HasProperty(d, o, p, a)) return kAudioHardwareUnknownPropertyError;
    UInt32 sel = a->mSelector;
    *settable = (o == kSpeakerVol && (sel == kAudioLevelControlPropertyScalarValue || sel == kAudioLevelControlPropertyDecibelValue))
        || (o == kCodecSrc && sel == kAudioSelectorControlPropertyCurrentItem)
        || (is_device(o) && (sel == kAudioDevicePropertyBufferFrameSize || sel == kAudioDevicePropertyNominalSampleRate))
        || (is_stream(o) && (sel == kAudioStreamPropertyIsActive || sel == kAudioStreamPropertyVirtualFormat || sel == kAudioStreamPropertyPhysicalFormat));
    return kAudioHardwareNoError;
}

static OSStatus SetPropertyData(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p,
                                const AudioObjectPropertyAddress *a, UInt32 qs, const void *q,
                                UInt32 size, const void *data)
{
    (void)qs; (void)q;
    Boolean ok = false;
    OSStatus st = IsPropertySettable(d, o, p, a, &ok);
    if (st != kAudioHardwareNoError) return st;
    if (!ok) return kAudioHardwareUnsupportedOperationError;
    if (o == kSpeakerVol) {
        if (size < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
        Float32 v = *(const Float32 *)data;
        if (a->mSelector == kAudioLevelControlPropertyDecibelValue) v = db_to_scalar(v);
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        speaker_volume = v;
        if (host_ref && host_ref->PropertiesChanged) {
            static const AudioObjectPropertyAddress changed[2] = {
                { kAudioLevelControlPropertyScalarValue, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain },
                { kAudioLevelControlPropertyDecibelValue, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain },
            };
            host_ref->PropertiesChanged(host_ref, kSpeakerVol, 2, changed);
        }
        return kAudioHardwareNoError;
    }
    if (o == kCodecSrc) {
        if (size < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
        return *(const UInt32 *)data == kPearlMicSourceInternal ? kAudioHardwareNoError : kAudioHardwareUnsupportedOperationError;
    }
    if (is_device(o)) {
        struct pearl_dev *dev = dev_of(o);
        if (a->mSelector == kAudioDevicePropertyBufferFrameSize) {
            if (size < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
            UInt32 f = *(const UInt32 *)data;
            if (f < BUF_FRAMES_MIN) f = BUF_FRAMES_MIN;
            if (f > BUF_FRAMES_MAX) f = BUF_FRAMES_MAX;
            dev->buf_frames = f;
            return kAudioHardwareNoError;
        }
        if (a->mSelector == kAudioDevicePropertyNominalSampleRate) {
            if (size < sizeof(Float64)) return kAudioHardwareBadPropertySizeError;
            return (*(const Float64 *)data == PEARL_HAL_RATE) ? kAudioHardwareNoError : kAudioDeviceUnsupportedFormatError;
        }
    }
    if (is_stream(o)) {
        if (a->mSelector == kAudioStreamPropertyIsActive) {
            if (size < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
            stream_inactive[o] = (*(const UInt32 *)data == 0);
            return kAudioHardwareNoError;
        }
        if (size < sizeof(AudioStreamBasicDescription)) return kAudioHardwareBadPropertySizeError;
        const AudioStreamBasicDescription *f = (const AudioStreamBasicDescription *)data;
        if (f->mSampleRate != PEARL_HAL_RATE || f->mChannelsPerFrame != stream_channels(o))
            return kAudioDeviceUnsupportedFormatError;
        return kAudioHardwareNoError;
    }
    return kAudioHardwareNoError;
}

static OSStatus StartIO(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 cid)
{
    if (d != driver_ref || !is_device(o)) return kAudioHardwareBadObjectError;
    struct pearl_dev *dev = dev_of(o);
    pthread_mutex_lock(&state_lock);
    say("StartIO dev=%u cid=%u running=%u", (unsigned)o, (unsigned)cid, (unsigned)dev->running);
    if (dev->running++ == 0) {
        mach_timebase_info_data_t tb = { 1, 1 };
        mach_timebase_info(&tb);
        dev->clock.anchor = mach_absolute_time();
        dev->clock.periods = 0;
        dev->clock.ticks_per_period = ((double)PEARL_HAL_PERIOD_FRAMES / (double)PEARL_HAL_RATE) * (1e9 * (double)tb.denom / (double)tb.numer);
        if (dev->id == kSpeaker) {
            pearl_hal_ring_reset(&ring);
            atomic_store(&writer_run, 1);
            writer_started = (pthread_create(&writer, NULL, writer_main, NULL) == 0);
        } else if (dev->id == kActuator) {
            atomic_store(&act_active_frames, 0);
            atomic_store(&act_peak_q15, 0);
            atomic_store(&act_writer_run, 1);
            act_writer_started = (pthread_create(&act_writer, NULL, actuator_main, NULL) == 0);
        }
    }
    pthread_mutex_unlock(&state_lock);
    return kAudioHardwareNoError;
}

static OSStatus StopIO(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 cid)
{
    if (d != driver_ref || !is_device(o)) return kAudioHardwareBadObjectError;
    struct pearl_dev *dev = dev_of(o);
    int join_writer = 0, join_act = 0;
    pthread_mutex_lock(&state_lock);
    say("StopIO dev=%u cid=%u running=%u", (unsigned)o, (unsigned)cid, (unsigned)dev->running);
    if (dev->running && --dev->running == 0) {
        if (dev->id == kSpeaker && writer_started) { atomic_store(&writer_run, 0); writer_started = 0; join_writer = 1; }
        else if (dev->id == kActuator && act_writer_started) { atomic_store(&act_writer_run, 0); act_writer_started = 0; join_act = 1; }
    }
    pthread_mutex_unlock(&state_lock);
    if (join_writer) pthread_join(writer, NULL);
    if (join_act) pthread_join(act_writer, NULL);
    return kAudioHardwareNoError;
}

static OSStatus GetZeroTimeStamp(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 cid,
                                 Float64 *sample, UInt64 *host, UInt64 *seed)
{
    (void)cid;
    if (d != driver_ref || !is_device(o)) return kAudioHardwareBadObjectError;
    struct pearl_dev *dev = dev_of(o);
    pearl_hal_clock_zero(&dev->clock, mach_absolute_time(), sample, host);
    if (seed) *seed = 1;
    return kAudioHardwareNoError;
}

static OSStatus WillDoIOOperation(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 cid,
                                  UInt32 op, Boolean *will, Boolean *inplace)
{
    (void)cid;
    if (d != driver_ref || !is_device(o)) return kAudioHardwareBadObjectError;
    struct pearl_dev *dev = dev_of(o);
    *will = (op == kAudioServerPlugInIOOperationWriteMix && dev->out_stream != 0)
         || (op == kAudioServerPlugInIOOperationReadInput && dev->in_stream != 0);
    *inplace = true;
    return kAudioHardwareNoError;
}

static OSStatus BeginIOOperation(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 cid,
                                 UInt32 op, UInt32 frames, const AudioServerPlugInIOCycleInfo *ci)
{
    (void)d; (void)o; (void)cid; (void)op; (void)frames; (void)ci;
    return kAudioHardwareNoError;
}

static OSStatus DoIOOperation(AudioServerPlugInDriverRef d, AudioObjectID o, AudioObjectID s,
                              UInt32 cid, UInt32 op, UInt32 frames,
                              const AudioServerPlugInIOCycleInfo *ci, void *main_buf, void *sec_buf)
{
    (void)cid; (void)ci; (void)sec_buf;
    if (d != driver_ref || !is_device(o)) return kAudioHardwareBadObjectError;
    if (!main_buf || !frames) return kAudioHardwareNoError;
    if (op == kAudioServerPlugInIOOperationReadInput) {
        UInt32 ch = stream_channels(s);
        if (!ch) ch = dev_of(o)->in_ch;
        memset(main_buf, 0, (size_t)frames * ch * sizeof(Float32));
        return kAudioHardwareNoError;
    }
    if (op == kAudioServerPlugInIOOperationWriteMix && o == kSpeaker) {
        const float *src = (const float *)main_buf;
        float gain = speaker_volume;
        float scaled[WRITE_FRAMES * PEARL_HAL_CHANNELS];
        while (frames) {
            UInt32 chunk = frames > WRITE_FRAMES ? WRITE_FRAMES : frames;
            UInt32 samples = chunk * PEARL_HAL_CHANNELS;
            if (gain < 0.999f) {
                for (UInt32 i = 0; i < samples; i++) scaled[i] = src[i] * gain;
                pearl_hal_ring_push(&ring, scaled, chunk);
            } else {
                pearl_hal_ring_push(&ring, src, chunk);
            }
            src += samples;
            frames -= chunk;
        }
    } else if (op == kAudioServerPlugInIOOperationWriteMix && o == kActuator) {
        const float *src = (const float *)main_buf;
        uint32_t peak = 0;
        for (UInt32 i = 0; i < frames; i++) {
            float v = src[i];
            if (!(v >= -10.0f && v <= 10.0f)) continue;
            if (v < 0.0f) v = -v;
            if (v > 1.0f) v = 1.0f;
            uint32_t q = (uint32_t)(v * 32767.0f);
            if (q > peak) peak = q;
        }
        if (peak >= 256U) {
            uint32_t cur = atomic_load_explicit(&act_peak_q15, memory_order_relaxed);
            while (peak > cur && !atomic_compare_exchange_weak_explicit(&act_peak_q15, &cur, peak, memory_order_acq_rel, memory_order_relaxed)) {}
            atomic_fetch_add_explicit(&act_active_frames, frames, memory_order_acq_rel);
        }
    }
    return kAudioHardwareNoError;
}

static OSStatus EndIOOperation(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 cid,
                               UInt32 op, UInt32 frames, const AudioServerPlugInIOCycleInfo *ci)
{
    (void)d; (void)o; (void)cid; (void)op; (void)frames; (void)ci;
    return kAudioHardwareNoError;
}

static AudioServerPlugInDriverInterface vtable = {
    NULL, QueryInterface, AddRef, Release, Initialize, CreateDevice, DestroyDevice,
    AddDeviceClient, RemoveDeviceClient, PerformConfig, AbortConfig, HasProperty,
    IsPropertySettable, GetPropertyDataSize, GetPropertyData, SetPropertyData,
    StartIO, StopIO, GetZeroTimeStamp, WillDoIOOperation, BeginIOOperation,
    DoIOOperation, EndIOOperation,
};

__attribute__((visibility("default")))
void *PearlAudioFactory(CFAllocatorRef alloc, CFUUIDRef type)
{
    (void)alloc; (void)type;
    say("PearlAudioFactory called");
    return driver_ref;
}
