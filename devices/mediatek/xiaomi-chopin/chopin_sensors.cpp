/* SPDX-License-Identifier: MIT */
/* Xiaomi Chopin Auto-Brightness (ALS) + Raise-to-Wake + Accelerometer HID glue. */
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <kern/clock.h>
#include <string.h>

#include "IOHIDEventService.h"
#include "IOHIDEvent.h"
#include "IOHIDKeys.h"
#include "IOHIDUsageTables.h"

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

struct chopin_sensor_sample {
    int32_t lux, ax, ay, az;
    uint8_t has_als, has_accel, has_pickup, scp_ready;
};

extern "C" {
int  chopin_scp_init(void);
void chopin_scp_poll(struct chopin_sensor_sample *out);
void chopin_backlight_auto_set(unsigned level, unsigned duration_ms, int32_t lux);
void yukino_hid_key(int key, int down);
int  yukino_display_is_off(void);
uint64_t mach_absolute_time(void);
}

static uint64_t sensNowMS(void)
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000ULL;
}

static unsigned luxToBacklight(int32_t lux)
{
    if (lux < 0) lux = 0;
    static const struct { int32_t lux; unsigned bl; } pts[] = {
        { 0, 120U }, { 2, 145U }, { 15, 360U }, { 80, 760U },
        { 300, 1180U }, { 1500, 1660U }, { 8000, 2047U },
    };
    const unsigned n = (unsigned)(sizeof(pts) / sizeof(pts[0]));
    if (lux >= pts[n - 1].lux) return pts[n - 1].bl;
    for (unsigned i = 0; i + 1U < n; ++i) {
        if (lux <= pts[i + 1U].lux) {
            int32_t dx = pts[i + 1U].lux - pts[i].lux;
            int32_t dy = (int32_t)pts[i + 1U].bl - (int32_t)pts[i].bl;
            if (dx <= 0) return pts[i].bl;
            return (unsigned)((int32_t)pts[i].bl + ((lux - pts[i].lux) * dy) / dx);
        }
    }
    return 760U;
}

class YukinoHIDALS : public IOHIDEventService {
    OSDeclareDefaultStructors(YukinoHIDALS);
    int32_t fLastLux;
    int32_t fLastDispatchedLux;
    uint32_t fDispatchCount;
    uint32_t fReportIntervalUS;
    uint64_t fLastDispatchMS;
    IOHIDEvent *makeALSEvent(int32_t lux);
    void dispatchLuxNow(int32_t lux, uint64_t now);
public:
    virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    virtual IOHIDEvent *copyEvent(IOHIDEventType type, IOHIDEvent *matching = 0, IOOptionBits options = 0) APPLE_KEXT_OVERRIDE;
    virtual IOHIDEvent *copyMatchingEvent(OSDictionary *matching) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
    void reportLux(int32_t lux, uint64_t now);
protected:
    virtual UInt32 getPrimaryUsagePage() APPLE_KEXT_OVERRIDE { return 0xFF00U; }
    virtual UInt32 getPrimaryUsage() APPLE_KEXT_OVERRIDE { return 4U; }
    virtual UInt32 getProductID() APPLE_KEXT_OVERRIDE { return 3U; }
    virtual UInt32 getReportInterval() APPLE_KEXT_OVERRIDE { return fReportIntervalUS ? fReportIntervalUS : 200000U; }
    virtual OSString *getProduct() APPLE_KEXT_OVERRIDE {
        return OSString::withCString("Yukino Ambient Light Sensor");
    }
};
OSDefineMetaClassAndStructors(YukinoHIDALS, IOHIDEventService);

bool YukinoHIDALS::start(IOService *provider)
{
    fLastLux = 300;
    fLastDispatchedLux = -1;
    fDispatchCount = 0;
    fReportIntervalUS = 200000U;
    fLastDispatchMS = 0;
    if (!IOHIDEventService::start(provider)) return false;
    setProperty("Built-In", kOSBooleanTrue);
    setProperty("LocationID", 0ULL, 32);
    setProperty("ReportInterval", 200000ULL, 32);
    setProperty("SensorPropertyReportingState", 1ULL, 32);
    setProperty("Orientation", 1ULL, 32);
    setProperty("Placement", 1ULL, 32);
    setProperty("ALSSensorType", 1ULL, 32);
    registerService();
    return true;
}

IOHIDEvent *YukinoHIDALS::makeALSEvent(int32_t lux)
{
    UInt32 u = lux < 0 ? 0U : (UInt32)lux;
    UInt32 fx = u > 30000U ? 30000U : u;
    IOHIDEvent *ev = IOHIDEvent::ambientLightSensorEvent(
        mach_absolute_time(), u, u, 0, 0, 0, 0);
    if (ev) {
        ev->setFixedValue(kIOHIDEventFieldAmbientLightSensorIlluminance, (IOFixed)(fx << 16));
        ev->setIntegerValue(kIOHIDEventFieldAmbientLightColorSpace, kIOHIDEventColorSpaceXYZ);
        ev->setFixedValue(kIOHIDEventFieldAmbientLightColorComponent0, (IOFixed)(((fx * 95ULL) / 100ULL) << 16));
        ev->setFixedValue(kIOHIDEventFieldAmbientLightColorComponent1, (IOFixed)(fx << 16));
        ev->setFixedValue(kIOHIDEventFieldAmbientLightColorComponent2, (IOFixed)(((fx * 109ULL) / 100ULL) << 16));
        ev->setFixedValue(kIOHIDEventFieldAmbientLightSensorColorTemperature, (IOFixed)(6500U << 16));
    }
    return ev;
}

void YukinoHIDALS::dispatchLuxNow(int32_t lux, uint64_t now)
{
    IOHIDEvent *ev = makeALSEvent(lux);
    if (ev) {
        dispatchEvent(ev);
        ev->release();
        fLastDispatchMS = now;
        fLastDispatchedLux = lux;
        ++fDispatchCount;
        if (fDispatchCount <= 5 || (fDispatchCount % 25U) == 0U) {
            IOLog("YukinoXNU ALS: dispatch #%u lux=%d ri=%u\n",
                  (unsigned)fDispatchCount, (int)lux, (unsigned)fReportIntervalUS);
        }
    }
}

IOHIDEvent *YukinoHIDALS::copyEvent(IOHIDEventType type, IOHIDEvent *matching __unused, IOOptionBits options __unused)
{
    if (type != kIOHIDEventTypeAmbientLightSensor && type != kIOHIDEventTypeNULL)
        return NULL;
    IOLog("YukinoXNU ALS: copyEvent type=%u lux=%d\n", (unsigned)type, (int)fLastLux);
    return makeALSEvent(fLastLux);
}

IOHIDEvent *YukinoHIDALS::copyMatchingEvent(OSDictionary *matching __unused)
{
    IOLog("YukinoXNU ALS: copyMatchingEvent lux=%d\n", (int)fLastLux);
    return makeALSEvent(fLastLux);
}

IOReturn YukinoHIDALS::setProperties(OSObject *properties)
{
    OSDictionary *d = OSDynamicCast(OSDictionary, properties);
    if (!d) return kIOReturnBadArgument;
    bool wake_dispatch = false;
    OSCollectionIterator *it = OSCollectionIterator::withCollection(d);
    if (it) {
        const OSSymbol *key;
        while ((key = OSDynamicCast(OSSymbol, it->getNextObject())) != NULL) {
            OSObject *val = d->getObject(key);
            if (val) setProperty(key, val);
            const char *ks = key->getCStringNoCopy();
            OSNumber *num = OSDynamicCast(OSNumber, val);
            if (num) {
                uint64_t uv = num->unsigned64BitValue();
                if (ks && strcmp(ks, "ReportInterval") == 0) {
                    uint32_t prev = fReportIntervalUS;
                    fReportIntervalUS = (uint32_t)uv;
                    if (prev == 0U && fReportIntervalUS > 0U) wake_dispatch = true;
                }
                IOLog("YukinoXNU ALS: setProp %s=%lld\n", ks ? ks : "?", (long long)uv);
            } else {
                IOLog("YukinoXNU ALS: setProp %s (type=%s)\n", ks ? ks : "?",
                      val ? val->getMetaClass()->getClassName() : "null");
            }
        }
        it->release();
    }
    if (wake_dispatch) dispatchLuxNow(fLastLux, sensNowMS());
    return kIOReturnSuccess;
}

void YukinoHIDALS::reportLux(int32_t lux, uint64_t now)
{
    fLastLux = lux < 0 ? 0 : lux;
    if (fReportIntervalUS == 0U) return;
    uint64_t intervalMS = fReportIntervalUS / 1000ULL;
    if (intervalMS < 40ULL) intervalMS = 40ULL;
    if (fLastDispatchMS == 0ULL || (now - fLastDispatchMS) >= intervalMS) {
        int32_t dl = fLastDispatchedLux < 0 ? 1000 : (fLastLux - fLastDispatchedLux);
        if (dl < 0) dl = -dl;
        if (dl >= 100) {
            IOLog("YukinoXNU ALS: jump lux=%d (prev=%d) ri=%u\n",
                  (int)fLastLux, (int)fLastDispatchedLux, (unsigned)fReportIntervalUS);
        }
        dispatchLuxNow(fLastLux, now);
    }
}

class YukinoHIDAccel : public IOHIDEventService {
    OSDeclareDefaultStructors(YukinoHIDAccel);
public:
    virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    void reportAccel(int32_t ax_mm, int32_t ay_mm, int32_t az_mm);
protected:
    virtual UInt32 getPrimaryUsagePage() APPLE_KEXT_OVERRIDE { return 0xFF00U; }
    virtual UInt32 getPrimaryUsage() APPLE_KEXT_OVERRIDE { return 3U; }
    virtual UInt32 getProductID() APPLE_KEXT_OVERRIDE { return 4U; }
    virtual UInt32 getReportInterval() APPLE_KEXT_OVERRIDE { return 40000U; }
    virtual OSString *getProduct() APPLE_KEXT_OVERRIDE {
        return OSString::withCString("Yukino Accelerometer");
    }
};
OSDefineMetaClassAndStructors(YukinoHIDAccel, IOHIDEventService);

bool YukinoHIDAccel::start(IOService *provider)
{
    if (!IOHIDEventService::start(provider)) return false;
    setProperty("SensorPropertyReportingState", 1ULL, 32);
    registerService();
    return true;
}

void YukinoHIDAccel::reportAccel(int32_t ax_mm, int32_t ay_mm, int32_t az_mm)
{
    IOFixed fx = (IOFixed)(((int64_t)ax_mm * 65536LL) / 9807LL);
    IOFixed fy = (IOFixed)(((int64_t)ay_mm * 65536LL) / 9807LL);
    IOFixed fz = (IOFixed)(((int64_t)az_mm * 65536LL) / 9807LL);
    IOHIDEvent *ev = IOHIDEvent::accelerometerEvent(
        mach_absolute_time(), fx, fy, fz, 0, 0, 0, 0);
    if (ev) { dispatchEvent(ev); ev->release(); }
}

class ChopinSensorHub : public IOService {
    OSDeclareDefaultStructors(ChopinSensorHub);
    IOWorkLoop *fLoop;
    IOTimerEventSource *fTimer;
    YukinoHIDALS *fALS;
    YukinoHIDAccel *fAccel;
    bool fStarted, fHasEma, fHasAutoBL, fArmed, fWakeKeyDown;
    int32_t fEmaLux;
    unsigned fLastAutoBL;
    uint64_t fRestMS, fRaiseMS, fLastWakeMS, fWakeKeyDownMS;
    static void tick(OSObject *, IOTimerEventSource *);
    void handleALS(int32_t lux, uint64_t now);
    void handleAccel(int32_t ax, int32_t ay, int32_t az, bool hw_pickup, uint64_t now);
    void triggerWake(const char *src, int32_t ax, int32_t ay, int32_t az, uint64_t now);
public:
    virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    virtual void free() APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(ChopinSensorHub, IOService);

bool ChopinSensorHub::start(IOService *provider)
{
    if (!IOService::start(provider)) return false;
    if (chopin_scp_init() != 0) return false;

    fALS = OSTypeAlloc(YukinoHIDALS);
    if (fALS && (!fALS->init() || !fALS->attach(this) || !fALS->start(this))) {
        fALS->release(); fALS = NULL;
    }
    fAccel = OSTypeAlloc(YukinoHIDAccel);
    if (fAccel && (!fAccel->init() || !fAccel->attach(this) || !fAccel->start(this))) {
        fAccel->release(); fAccel = NULL;
    }

    fLoop = IOWorkLoop::workLoop();
    fTimer = IOTimerEventSource::timerEventSource(this, &ChopinSensorHub::tick);
    if (!fLoop || !fTimer || fLoop->addEventSource(fTimer) != kIOReturnSuccess)
        return false;

    fStarted = true;
    fTimer->setTimeoutMS(20);
    IOLog("YukinoXNU: ChopinSensorHub started (ALS=%d Accel=%d)\n",
          fALS ? 1 : 0, fAccel ? 1 : 0);
    return true;
}

void ChopinSensorHub::free()
{
    if (fTimer) {
        fTimer->cancelTimeout();
        if (fLoop) fLoop->removeEventSource(fTimer);
    }
    OSSafeReleaseNULL(fTimer); OSSafeReleaseNULL(fLoop);
    OSSafeReleaseNULL(fALS);   OSSafeReleaseNULL(fAccel);
    IOService::free();
}

void ChopinSensorHub::handleALS(int32_t lux, uint64_t now)
{
    if (lux < 0) lux = 0;
    if (!fHasEma) { fEmaLux = lux; fHasEma = true; }
    else if (lux > fEmaLux + 200) { fEmaLux = (fEmaLux + lux * 3) / 4; }
    else { fEmaLux = (fEmaLux * 3 + lux) / 4; }
    if (fALS) fALS->reportLux(fEmaLux, now);
    unsigned target = luxToBacklight(fEmaLux);
    int diff = fHasAutoBL ? ((int)target - (int)fLastAutoBL) : 1000;
    int abs_diff = diff < 0 ? -diff : diff;
    if (!fHasAutoBL || abs_diff >= 24) {
        unsigned dur = (diff > 0) ? 350U : 900U;
        fLastAutoBL = target;
        fHasAutoBL = true;
        chopin_backlight_auto_set(target, dur, fEmaLux);
    }
}

void ChopinSensorHub::triggerWake(const char *src, int32_t ax, int32_t ay, int32_t az, uint64_t now)
{
    if (now - fLastWakeMS < 2500ULL) return;
    fLastWakeMS = now; fArmed = false; fRestMS = 0; fRaiseMS = 0;
    fWakeKeyDown = true; fWakeKeyDownMS = now;
    yukino_hid_key(0, 1);
    IOLog("YukinoXNU: RaiseToWake triggered (%s acc=%d,%d,%d)\n", src, ax, ay, az);
}

void ChopinSensorHub::handleAccel(int32_t ax, int32_t ay, int32_t az, bool hw_pickup, uint64_t now)
{
    if (!yukino_display_is_off()) {
        fArmed = false; fRestMS = 0; fRaiseMS = 0;
        if (fAccel) fAccel->reportAccel(ax, ay, az);
        return;
    }
    if (hw_pickup) { triggerWake("scp_pickup", ax, ay, az, now); return; }

    int32_t abs_ax = ax < 0 ? -ax : ax;
    int32_t abs_ay = ay < 0 ? -ay : ay;
    bool is_rest = (az > 7000 && abs_ay < 3500) || (ay < -5500) || (az < -6500);
    bool is_raised = (ay > 4200 && az > 2000 && abs_ax < 5200);

    if (is_rest) {
        fRaiseMS = 0;
        if (!fRestMS) fRestMS = now;
        else if (now - fRestMS >= 350ULL) fArmed = true;
    } else if (fArmed && is_raised) {
        if (!fRaiseMS) fRaiseMS = now;
        else if (now - fRaiseMS >= 120ULL) triggerWake("accel_tilt", ax, ay, az, now);
    } else {
        fRaiseMS = 0;
    }
}

void ChopinSensorHub::tick(OSObject *owner, IOTimerEventSource *sender)
{
    ChopinSensorHub *s = OSDynamicCast(ChopinSensorHub, owner);
    if (!s || !s->fStarted) return;

    uint64_t now = sensNowMS();
    if (s->fWakeKeyDown && (now - s->fWakeKeyDownMS >= 40ULL)) {
        s->fWakeKeyDown = false;
        yukino_hid_key(0, 0);
    }

    struct chopin_sensor_sample sample;
    chopin_scp_poll(&sample);
    if (sample.has_als) s->handleALS(sample.lux, now);
    if (sample.has_accel || sample.has_pickup)
        s->handleAccel(sample.ax, sample.ay, sample.az, sample.has_pickup != 0, now);

    sender->setTimeoutMS(20);
}

extern "C" int chopin_sensors_start(void *provider)
{
    ChopinSensorHub *s = OSTypeAlloc(ChopinSensorHub);
    if (!s) return -1;
    bool attached = s->init() && s->attach((IOService *)provider);
    bool ok = attached && s->start((IOService *)provider);
    if (!ok && attached) s->detach((IOService *)provider);
    s->release();
    return ok ? 0 : -1;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
