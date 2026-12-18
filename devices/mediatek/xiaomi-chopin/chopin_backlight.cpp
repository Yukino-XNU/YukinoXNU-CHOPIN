/* SPDX-License-Identifier: MIT */
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <kern/clock.h>

#define CHOPIN_BL_MAX 2047U

extern "C" int chopin_backlight_get_level(unsigned *out_level);
extern "C" int chopin_backlight_set_level(unsigned level);
extern "C" void chopin_backlight_set(int on);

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
    unsigned fUser, fLastLit, fActual, fFrom, fTarget, fDuration;
    uint64_t fStart, fGeneration;
    bool fOff, fFailed, fStopping;
    bool publishLevel(unsigned value);
    void request(unsigned level, unsigned duration, bool power, bool on);
    static void tick(OSObject *, IOTimerEventSource *);
public:
    bool start(IOService *) APPLE_KEXT_OVERRIDE;
    void stop(IOService *) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
    IOReturn setProperties(OSObject *) APPLE_KEXT_OVERRIDE;
    void power(bool on) { request(0, 0, true, on); }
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

bool AppleARMBacklight::start(IOService *provider)
{
    if (!IOService::start(provider)) return false;
    unsigned initial = 0;
    if (chopin_backlight_get_level(&initial) != 0) return false;
    if (initial > CHOPIN_BL_MAX) initial = CHOPIN_BL_MAX;
    fUser = fActual = fFrom = fTarget = initial;
    fLastLit = initial ? initial : (CHOPIN_BL_MAX / 2U);
    fLock = IOLockAlloc();
    fLoop = IOWorkLoop::workLoop();
    fTimer = IOTimerEventSource::timerEventSource(this, &AppleARMBacklight::tick);
    if (!fLock || !fLoop || !fTimer ||
        fLoop->addEventSource(fTimer) != kIOReturnSuccess ||
        !publishLevel(fActual) || !setProperty("backlight-control", kOSBooleanTrue))
        return false;
    if (!gBlActiveLock) gBlActiveLock = IOLockAlloc();
    if (!gBlActiveLock) return false;
    IOLockLock(gBlActiveLock);
    if (gBlActive) { IOLockUnlock(gBlActiveLock); return false; }
    gBlActive = this;
    IOLockUnlock(gBlActiveLock);
    registerService();
    IOLog("YukinoXNU: BL AppleARMBacklight published 0..%u initial=%u\n", CHOPIN_BL_MAX, fActual);
    return true;
}

void AppleARMBacklight::request(unsigned level, unsigned duration, bool power, bool on)
{
    bool restore = false; unsigned restored = 0;
    IOLockLock(fLock);
    if (fFailed || fStopping) { IOLockUnlock(fLock); return; }
    if (power) {
        if (on && fOff && !fUser) { fUser = fLastLit; restore = true; restored = fUser; }
        fOff = !on;
    } else {
        fUser = level;
        if (level) fLastLit = level;
    }
    fFrom = fActual;
    fTarget = fOff ? 0 : fUser;
    fDuration = duration > 5000 ? 5000 : duration;
    fStart = blNowMS();
    ++fGeneration;
    fTimer->setTimeoutMS(0);
    IOLockUnlock(fLock);
    if (restore) IOLog("YukinoXNU: BL wake restore=%u\n", restored);
}

IOReturn AppleARMBacklight::setProperties(OSObject *properties)
{
    OSDictionary *d = OSDynamicCast(OSDictionary, properties);
    if (!d) return kIOReturnBadArgument;
    OSNumber *b = OSDynamicCast(OSNumber, d->getObject("brightness"));
    if (!b) return kIOReturnUnsupported;
    int64_t raw = (int32_t)b->unsigned32BitValue();
    unsigned level = raw < 0 ? 0 : (raw > (int64_t)CHOPIN_BL_MAX ? CHOPIN_BL_MAX : (unsigned)raw);
    OSNumber *fade = OSDynamicCast(OSNumber, d->getObject("FadePeriod"));
    uint64_t ms = fade ? ((uint64_t)fade->unsigned32BitValue() * 1000ULL) >> 16 : 0;
    IOLockLock(fLock);
    bool failed = fFailed || fStopping;
    IOLockUnlock(fLock);
    if (failed) return kIOReturnNotReady;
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
    return ok ? 0 : -1;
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
