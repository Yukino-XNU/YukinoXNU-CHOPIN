/* SPDX-License-Identifier: MIT */
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/clock.h>

#define CHOPIN_BL_MAX 2047U

extern "C" int chopin_backlight_get_level(unsigned *out_level);
extern "C" int chopin_backlight_set_level(unsigned level);
extern "C" void chopin_backlight_set(int on);
extern "C" __attribute__((weak)) int chopin_sensors_start(void *) { return -1; }

static unsigned chopin_bl_fade(unsigned from, unsigned to, uint64_t elapsed, uint64_t duration)
{
    if (!duration || elapsed >= duration || from == to) return to;
    if (to > from) return from + (unsigned)(((uint64_t)(to - from) * elapsed) / duration);
    return from - (unsigned)(((uint64_t)(from - to) * elapsed) / duration);
}

class AppleARMBacklight : public IOService {
    OSDeclareDefaultStructors(AppleARMBacklight);
    IOLock *fLock;
    IOWorkLoop *fLoop;
    IOTimerEventSource *fTimer;
    unsigned fUser, fLastLit, fActual, fFrom, fTarget, fDuration, fAutoTarget;
    uint32_t fAutoSeq;
    uint64_t fStart, fGeneration, fSyncGraceMS;
    bool fOff, fFailed, fStopping, fManualLock;
    int32_t fManualLux, fLastLux;
    bool publishLevel(unsigned value);
    bool publishCalibration();
    void publishAuto(unsigned level, uint32_t seq);
    void request(unsigned level, unsigned duration, bool power, bool on);
    static void tick(OSObject *, IOTimerEventSource *);
public:
    bool start(IOService *) APPLE_KEXT_OVERRIDE;
    void stop(IOService *) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
    IOReturn setProperties(OSObject *) APPLE_KEXT_OVERRIDE;
    void power(bool on) { request(0, 0, true, on); }
    void autoSet(unsigned level, unsigned duration, int32_t lux);
};
OSDefineMetaClassAndStructors(AppleARMBacklight, IOService);

static IOLock *gBlActiveLock;
static AppleARMBacklight *gBlActive;

static uint64_t blNowMS()
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000ULL;
}

bool AppleARMBacklight::publishLevel(unsigned value)
{
    OSDictionary *b = OSDictionary::withCapacity(3);
    OSDictionary *p = OSDictionary::withCapacity(1);
    OSNumber *lo = OSNumber::withNumber(0ULL, 32);
    OSNumber *hi = OSNumber::withNumber((unsigned long long)CHOPIN_BL_MAX, 32);
    OSNumber *v = OSNumber::withNumber((unsigned long long)value, 32);
    bool ok = b && p && lo && hi && v && b->setObject("min", lo) &&
        b->setObject("max", hi) && b->setObject("value", v) &&
        p->setObject("brightness", b) && setProperty("IODisplayParameters", p);
    OSSafeReleaseNULL(lo); OSSafeReleaseNULL(hi); OSSafeReleaseNULL(v);
    OSSafeReleaseNULL(b); OSSafeReleaseNULL(p);
    return ok;
}

void AppleARMBacklight::publishAuto(unsigned level, uint32_t seq)
{
    setProperty("auto-level", (unsigned long long)level, 32);
    setProperty("auto-seq", (unsigned long long)seq, 32);
}

static const int32_t kChopinMktTable[33] = {
    131072, 155756, 185089, 219946,
    261368, 310590, 369083, 438591,
    521189, 619342, 735980, 874585,
    1039292, 1235017, 1467603, 1743991,
    2072430, 2462723, 2926518, 3477657,
    4132591, 4910866, 5835710, 6934726,
    8240716, 9792657, 11636870, 13828396,
    16432644, 19527339, 23204846, 27574923,
    32768000,
};

static unsigned chopin_nits_to_level(uint32_t nits_16_16)
{
    if (nits_16_16 == 0U) return 0U;
    if ((int32_t)nits_16_16 <= kChopinMktTable[0]) return 120U;
    if ((int32_t)nits_16_16 >= kChopinMktTable[32]) return CHOPIN_BL_MAX;
    for (unsigned i = 0; i < 32U; ++i) {
        int32_t lo = kChopinMktTable[i];
        int32_t hi = kChopinMktTable[i + 1U];
        if ((int32_t)nits_16_16 <= hi) {
            uint64_t num = (uint64_t)((int32_t)nits_16_16 - lo);
            uint64_t den = (uint64_t)(hi - lo);
            uint64_t pos_16 = ((uint64_t)i << 16) + (den ? ((num << 16) / den) : 0ULL);
            unsigned lvl = (unsigned)((pos_16 * (uint64_t)CHOPIN_BL_MAX + (16ULL << 16)) / (32ULL << 16));
            if (lvl < 120U) lvl = 120U;
            return lvl > CHOPIN_BL_MAX ? CHOPIN_BL_MAX : lvl;
        }
    }
    return CHOPIN_BL_MAX;
}

bool AppleARMBacklight::publishCalibration()
{
    static const struct { const char *k; uint32_t v; } cal_entries[] = {
        { "current-for-max-backlight",  20U << 16 },
        { "current-for-mid-backlight",  10U << 16 },
        { "hardware-max-current-limit", 20U << 16 },
        { "lMaxProduct",               500U << 16 },
        { "lMidProduct",               150U << 16 },
        { "lMinProduct",                 2U << 16 },
        { "lMaxPanel",                 500U << 16 },
        { "lMidPanel",                 150U << 16 },
        { "lMinPanel",                   2U << 16 },
        { "milliAmps2NitsScaleFactor",  25U << 16 },
    };
    OSDictionary *cal = OSDictionary::withCapacity(10);
    if (!cal) return false;
    bool ok = true;
    for (unsigned i = 0; i < (unsigned)(sizeof(cal_entries) / sizeof(cal_entries[0])); ++i) {
        OSNumber *n = OSNumber::withNumber((unsigned long long)cal_entries[i].v, 32);
        if (!n || !cal->setObject(cal_entries[i].k, n)) ok = false;
        OSSafeReleaseNULL(n);
    }
    if (ok) ok = setProperty("backlight-calibration-parameters", cal);
    OSSafeReleaseNULL(cal);
    if (!ok) return false;

    OSData *mkt = OSData::withBytes(kChopinMktTable, sizeof(kChopinMktTable));
    if (!mkt) return false;
    ok = setProperty("backlight-marketing-table", mkt);
    OSSafeReleaseNULL(mkt);
    return ok;
}

bool AppleARMBacklight::start(IOService *provider)
{
    if (!IOService::start(provider)) return false;
    unsigned initial = 0;
    if (chopin_backlight_get_level(&initial) != 0) return false;
    if (initial > CHOPIN_BL_MAX) initial = CHOPIN_BL_MAX;
    fUser = fActual = fFrom = fTarget = fAutoTarget = initial;
    fLastLit = initial ? initial : (CHOPIN_BL_MAX / 2U);
    fAutoSeq = 1U;
    fSyncGraceMS = 0;
    fLock = IOLockAlloc();
    fLoop = IOWorkLoop::workLoop();
    fTimer = IOTimerEventSource::timerEventSource(this, &AppleARMBacklight::tick);
    if (!fLock || !fLoop || !fTimer ||
        fLoop->addEventSource(fTimer) != kIOReturnSuccess ||
        !publishLevel(fActual) || !publishCalibration() || !setProperty("backlight-control", kOSBooleanTrue))
        return false;
    if (!gBlActiveLock) gBlActiveLock = IOLockAlloc();
    if (!gBlActiveLock) return false;
    IOLockLock(gBlActiveLock);
    if (gBlActive) { IOLockUnlock(gBlActiveLock); return false; }
    gBlActive = this;
    IOLockUnlock(gBlActiveLock);
    publishAuto(fActual, fAutoSeq);
    registerService();
    IOLog("YukinoXNU: BL AppleARMBacklight published 0..%u initial=%u\n", CHOPIN_BL_MAX, fActual);
    return true;
}

void AppleARMBacklight::request(unsigned level, unsigned duration, bool power, bool on)
{
    bool restore = false; unsigned restored = 0; uint32_t pub_seq = 0;
    IOLockLock(fLock);
    if (fFailed || fStopping) { IOLockUnlock(fLock); return; }
    if (power) {
        if (on && fOff) { fManualLock = false; }
        if (on && fOff && !fUser) {
            fUser = fLastLit; restore = true; restored = fUser;
            fAutoTarget = fUser; pub_seq = ++fAutoSeq;
        }
        fOff = !on;
    } else {
        uint64_t now = blNowMS();
        bool in_grace = (fSyncGraceMS != 0 && (now - fSyncGraceMS) < 1000ULL);
        if (in_grace) fSyncGraceMS = 0;
        fUser = level;
        if (level) {
            fLastLit = level;
            if (!in_grace && now >= 15000ULL) { fManualLock = true; fManualLux = fLastLux; }
        }
    }
    fFrom = fActual;
    fTarget = fOff ? 0 : fUser;
    fDuration = duration > 5000 ? 5000 : duration;
    fStart = blNowMS();
    ++fGeneration;
    fTimer->setTimeoutMS(0);
    IOLockUnlock(fLock);
    if (restore) {
        publishAuto(restored, pub_seq);
        IOLog("YukinoXNU: BL wake restore=%u\n", restored);
    }
}

IOReturn AppleARMBacklight::setProperties(OSObject *properties)
{
    OSDictionary *d = OSDynamicCast(OSDictionary, properties);
    if (!d) return kIOReturnBadArgument;
    if (OSNumber *ack = OSDynamicCast(OSNumber, d->getObject("als-sync-ack"))) {
        IOLockLock(fLock);
        fSyncGraceMS = blNowMS();
        IOLockUnlock(fLock);
        IOLog("YukinoXNU: BL als-sync-ack seq=%u\n", (unsigned)ack->unsigned32BitValue());
        return kIOReturnSuccess;
    }
    bool handled_meta = false;
    if (OSDictionary *db = OSDynamicCast(OSDictionary, d->getObject("DisplayBrightness"))) {
        setProperty("DisplayBrightness", db);
        handled_meta = true;
        OSCollectionIterator *dit = OSCollectionIterator::withCollection(db);
        if (dit) {
            const OSSymbol *dk;
            while ((dk = OSDynamicCast(OSSymbol, dit->getNextObject())) != NULL) {
                OSObject *dv = db->getObject(dk);
                OSNumber *dn = OSDynamicCast(OSNumber, dv);
                if (dn) {
                    IOLog("YukinoXNU: BL DB.%s=0x%llx(%u)\n", dk->getCStringNoCopy(),
                          (unsigned long long)dn->unsigned64BitValue(), (unsigned)dn->numberOfBits());
                } else {
                    IOLog("YukinoXNU: BL DB.%s (type=%s)\n", dk->getCStringNoCopy(),
                          dv ? dv->getMetaClass()->getClassName() : "null");
                }
            }
            dit->release();
        }
    }
    if (OSObject *sp = d->getObject("DisplayBrightnessSliderPosition")) {
        setProperty("DisplayBrightnessSliderPosition", sp);
        handled_meta = true;
    }
    OSNumber *bn_num = NULL;
    if (OSObject *bn = d->getObject("brightness-nits")) {
        setProperty("brightness-nits", bn);
        bn_num = OSDynamicCast(OSNumber, bn);
        handled_meta = true;
    }
    if (OSObject *bnc = d->getObject("brightness-nits-cap")) {
        setProperty("brightness-nits-cap", bnc);
        handled_meta = true;
    }
    if (OSObject *ct = d->getObject("CompensationTweak")) {
        setProperty("CompensationTweak", ct);
        handled_meta = true;
    }
    OSNumber *b = OSDynamicCast(OSNumber, d->getObject("brightness"));
    if (!b) {
        if (bn_num) {
            uint32_t nits_fx = bn_num->unsigned32BitValue();
            unsigned lvl = chopin_nits_to_level(nits_fx);
            IOLockLock(fLock);
            bool failed = fFailed || fStopping;
            IOLockUnlock(fLock);
            if (!failed) {
                IOLog("YukinoXNU: BL setProp brightness-nits=%u -> lvl=%u\n", (unsigned)nits_fx, lvl);
                request(lvl, 120U, false, true);
            }
            return kIOReturnSuccess;
        }
        if (handled_meta) return kIOReturnSuccess;
        OSCollectionIterator *it = OSCollectionIterator::withCollection(d);
        if (it) {
            const OSSymbol *k;
            while ((k = OSDynamicCast(OSSymbol, it->getNextObject())) != NULL) {
                OSObject *v = d->getObject(k);
                OSNumber *n = OSDynamicCast(OSNumber, v);
                if (n) {
                    IOLog("YukinoXNU: BL setProp other %s=%lld\n", k->getCStringNoCopy(), (long long)n->unsigned64BitValue());
                } else {
                    IOLog("YukinoXNU: BL setProp other %s (type=%s)\n", k->getCStringNoCopy(),
                          v ? v->getMetaClass()->getClassName() : "null");
                }
            }
            it->release();
        }
        return kIOReturnUnsupported;
    }
    int64_t raw = (int32_t)b->unsigned32BitValue();
    unsigned level = raw < 0 ? 0 : (raw > (int64_t)CHOPIN_BL_MAX ? CHOPIN_BL_MAX : (unsigned)raw);
    OSNumber *fade = OSDynamicCast(OSNumber, d->getObject("FadePeriod"));
    uint64_t ms = fade ? ((uint64_t)fade->unsigned32BitValue() * 1000ULL) >> 16 : 0;
    IOLockLock(fLock);
    bool failed = fFailed || fStopping;
    IOLockUnlock(fLock);
    if (failed) return kIOReturnNotReady;
    IOLog("YukinoXNU: BL setProp raw=%lld lvl=%u ms=%llu\n", (long long)raw, level, (unsigned long long)ms);
    request(level, (unsigned)(ms > 5000 ? 5000 : ms), false, true);
    return kIOReturnSuccess;
}

void AppleARMBacklight::tick(OSObject *owner, IOTimerEventSource *)
{
    AppleARMBacklight *s = OSDynamicCast(AppleARMBacklight, owner);
    if (!s) return;
    IOLockLock(s->fLock);
    if (s->fFailed || s->fStopping) { IOLockUnlock(s->fLock); return; }
    uint64_t generation = s->fGeneration;
    unsigned level = chopin_bl_fade(s->fFrom, s->fTarget, blNowMS() - s->fStart, s->fDuration);
    IOLockUnlock(s->fLock);
    int error = chopin_backlight_set_level(level);
    bool finished = false, off = false; unsigned actual = 0;
    IOLockLock(s->fLock);
    if (error) {
        s->fFailed = true;
    } else {
        s->fActual = level;
        if (generation != s->fGeneration) {
            s->fFrom = level; s->fStart = blNowMS(); s->fTimer->setTimeoutMS(0);
        } else if (level != s->fTarget) {
            s->fTimer->setTimeoutMS(16);
        } else { finished = true; off = s->fOff; }
    }
    actual = s->fActual;
    IOLockUnlock(s->fLock);
    if (error) IOLog("YukinoXNU: BL I2C failed; last=%u\n", actual);
    else {
        s->publishLevel(level);
        if (finished) IOLog("YukinoXNU: BL level=%u power=%s\n", level, off ? "off" : "on");
    }
}

void AppleARMBacklight::stop(IOService *provider)
{
    if (gBlActiveLock) { IOLockLock(gBlActiveLock); if (gBlActive == this) gBlActive = NULL; IOLockUnlock(gBlActiveLock); }
    if (fLock) { IOLockLock(fLock); fStopping = true; IOLockUnlock(fLock); }
    if (fTimer) fTimer->cancelTimeout();
    if (fTimer && fLoop) fLoop->removeEventSource(fTimer);
    IOService::stop(provider);
}

void AppleARMBacklight::free()
{
    if (fTimer) { fTimer->cancelTimeout(); if (fLoop) fLoop->removeEventSource(fTimer); }
    OSSafeReleaseNULL(fTimer); OSSafeReleaseNULL(fLoop);
    if (fLock) { IOLockFree(fLock); fLock = NULL; }
    IOService::free();
}

extern "C" int chopin_backlight_start(void *provider)
{
    AppleARMBacklight *s = OSTypeAlloc(AppleARMBacklight);
    if (!s) return -1;
    bool attached = s->init() && s->attach((IOService *)provider);
    bool ok = attached && s->start((IOService *)provider);
    if (!ok && attached) s->detach((IOService *)provider);
    s->release();
    if (ok) (void)chopin_sensors_start(provider);
    return ok ? 0 : -1;
}

void AppleARMBacklight::autoSet(unsigned level, unsigned duration, int32_t lux)
{
    if (level > CHOPIN_BL_MAX) level = CHOPIN_BL_MAX;
    IOLockLock(fLock);
    fLastLux = lux;
    if (fOff || fFailed || fStopping) { IOLockUnlock(fLock); return; }
    if (fManualLock) {
        int32_t dl = lux - fManualLux;
        if (dl < 0) dl = -dl;
        bool big = (dl > 30) && (lux > fManualLux * 3 + 20 || fManualLux > lux * 3 + 20);
        if (!big) { IOLockUnlock(fLock); return; }
        fManualLock = false;
    }
    fUser = level;
    if (level) fLastLit = level;
    fAutoTarget = level;
    uint32_t seq = ++fAutoSeq;
    bool changed = (fTarget != level);
    fFrom = fActual;
    fTarget = level;
    fDuration = duration > 5000 ? 5000 : duration;
    fStart = blNowMS();
    ++fGeneration;
    fTimer->setTimeoutMS(0);
    IOLockUnlock(fLock);
    publishAuto(level, seq);
    if (changed) {
        IOLog("YukinoXNU: BL auto lux=%d -> lvl=%u seq=%u\n", (int)lux, level, seq);
    }
}

extern "C" void chopin_backlight_auto_set(unsigned level, unsigned duration_ms, int32_t lux)
{
    if (!gBlActiveLock) return;
    IOLockLock(gBlActiveLock);
    AppleARMBacklight *s = gBlActive;
    if (s) s->retain();
    IOLockUnlock(gBlActiveLock);
    if (s) { s->autoSet(level, duration_ms, lux); s->release(); }
}

extern "C" void chopin_backlight_power(int on)
{
    if (!gBlActiveLock) { chopin_backlight_set(on); return; }
    IOLockLock(gBlActiveLock);
    AppleARMBacklight *s = gBlActive;
    if (s) s->retain();
    IOLockUnlock(gBlActiveLock);
    if (s) { s->power(on != 0); s->release(); }
    else chopin_backlight_set(on);
}
