/* SPDX-License-Identifier: MIT */
/* Syncs kernel AppleARMBacklight auto-brightness target to iOS backboardd / Control Center
 * with high-rate cached-IOKit smooth iOS-style eased transitions + UIBacklightLevelChangedNotification. */
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <notify.h>
#include <math.h>
#include <stdint.h>
#include <dlfcn.h>
#include <unistd.h>

extern float BKSDisplayBrightnessGetCurrent(void);
extern void BKSDisplayBrightnessSetWithImplicitTransaction(float level, int unknown);

static int read_u32_prop(io_registry_entry_t svc, CFStringRef key, uint32_t *out)
{
    CFTypeRef ref = IORegistryEntryCreateCFProperty(svc, key, kCFAllocatorDefault, 0);
    if (!ref) return -1;
    int ok = 0;
    if (CFGetTypeID(ref) == CFNumberGetTypeID()) {
        int64_t v = 0;
        if (CFNumberGetValue((CFNumberRef)ref, kCFNumberSInt64Type, &v) && v >= 0) {
            *out = (uint32_t)v;
            ok = 1;
        }
    }
    CFRelease(ref);
    return ok ? 0 : -1;
}

static void write_u32_prop(io_registry_entry_t svc, CFStringRef key, uint32_t val)
{
    typedef kern_return_t (*set_prop_fn)(io_registry_entry_t, CFStringRef, CFTypeRef);
    static set_prop_fn fn = NULL;
    if (!fn) fn = (set_prop_fn)dlsym(RTLD_DEFAULT, "IORegistryEntrySetCFProperty");
    if (!fn) return;
    int64_t v = (int64_t)val;
    CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &v);
    if (num) {
        (void)fn(svc, key, num);
        CFRelease(num);
    }
}

static float clampf_01(float v)
{
    if (v < 0.05f) return 0.05f;
    if (v > 1.0f) return 1.0f;
    return v;
}

int main(void)
{
    io_service_t svc = 0;
    uint32_t last_seq = 0;
    int did_init = 0;
    int ramping = 0;
    float cur_val = 0.5f, target_val = 0.5f, last_sent = 0.5f, prev_sent = 0.5f;
    int sent_count = 0, drag_strikes = 0;

    sleep(3);

    for (;;) {
        if (!svc) {
            svc = IOServiceGetMatchingService(0, IOServiceMatching("AppleARMBacklight"));
            if (!svc) { usleep(500000); continue; }
        }

        uint32_t seq = 0, auto_lvl = 0;
        if (read_u32_prop(svc, CFSTR("auto-seq"), &seq) != 0 ||
            read_u32_prop(svc, CFSTR("auto-level"), &auto_lvl) != 0) {
            IOObjectRelease(svc); svc = 0;
            usleep(250000);
            continue;
        }

        if (auto_lvl > 0U && (!did_init || seq != last_seq)) {
            float want = clampf_01((float)auto_lvl / 2047.0f);
            if (!did_init || !ramping) {
                float cur_ui = BKSDisplayBrightnessGetCurrent();
                if (cur_ui < 0.0f || cur_ui > 1.0f) cur_ui = want;
                cur_val = cur_ui; last_sent = cur_ui; prev_sent = cur_ui;
                sent_count = 0; drag_strikes = 0;
                if (fabsf(want - cur_val) >= 0.015f) {
                    target_val = want;
                    ramping = 1;
                }
                did_init = 1;
            } else {
                target_val = want;
            }
            last_seq = seq;
        }

        if (ramping && sent_count >= 3) {
            float actual_ui = BKSDisplayBrightnessGetCurrent();
            if (fabsf(actual_ui - last_sent) > 0.07f &&
                fabsf(actual_ui - prev_sent) > 0.07f) {
                if (++drag_strikes >= 2) {
                    ramping = 0; sent_count = 0; drag_strikes = 0;
                }
            } else {
                drag_strikes = 0;
            }
        }

        if (ramping) {
            float delta = target_val - cur_val;
            float adelta = fabsf(delta);
            if (adelta <= 0.002f) {
                cur_val = target_val;
                ramping = 0;
            } else {
                float step;
                if (delta > 0.0f) {
                    step = delta * 0.045f;
                    if (step > 0.012f) step = 0.012f;
                    if (step < 0.002f) step = 0.002f;
                    if (step > delta) step = delta;
                    cur_val += step;
                } else {
                    step = adelta * 0.025f;
                    if (step > 0.006f) step = 0.006f;
                    if (step < 0.0015f) step = 0.0015f;
                    if (step > adelta) step = adelta;
                    cur_val -= step;
                }
                cur_val = clampf_01(cur_val);
            }
            prev_sent = last_sent;
            last_sent = cur_val;
            sent_count++;
            write_u32_prop(svc, CFSTR("als-sync-ack"), last_seq);
            BKSDisplayBrightnessSetWithImplicitTransaction(cur_val, 1);
            notify_post("UIBacklightLevelChangedNotification");
        }

        usleep(ramping ? 20000 : 40000);
    }
    return 0;
}
