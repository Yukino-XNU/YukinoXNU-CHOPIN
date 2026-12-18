#include <platform/keyprobe.h>
#include <platform/keyauth.h>
#ifndef LK_KEYPROBE_HOST_TEST
#include <platform/chopin_keys.h>
#include <lk/cpu.h>
#include <lk/pmsg_diag.h>
#include <lk/terminal.h>
#endif

static int emit_ok(const struct lk_keyprobe_ops *o, unsigned char stage,
                   lk_u64 a, lk_u64 b, lk_u64 c)
{
    return o->emit(o->ctx, stage, a, b, c, 0);
}

/* Shared integrated loop.  Every sample is counted before the read; the wait
 * loop also has an independent spin budget, so a stuck CNTPCT cannot hang. */
int lk_keyprobe_engine_run(const struct lk_keyprobe_ops *ops, lk_u64 frequency,
                           lk_u64 max_spin, lk_u32 max_polls,
                           struct lk_keyprobe_result *result)
{
    if (!ops || !ops->sample || !ops->ticks || !ops->emit || !result ||
        !max_spin || !max_polls || !frequency || frequency < 1000u ||
        frequency > 1000000000u)
        return KEYPROBE_STATE_ERR_ARG;
    *result = (struct lk_keyprobe_result){0};
    const lk_u64 limit = ~(lk_u64)0;
    if (frequency > limit / KEYPROBE_WINDOW_S) return KEYPROBE_STATE_ERR_OVERFLOW;
    lk_u64 window = (lk_u64)KEYPROBE_WINDOW_S * frequency;
    lk_u64 now = ops->ticks(ops->ctx);
    if (now > limit - window) return KEYPROBE_STATE_ERR_OVERFLOW;
    if (now > limit - window) return KEYPROBE_STATE_ERR_OVERFLOW;
    lk_u64 deadline = now + window;
    if (deadline > limit - frequency) return KEYPROBE_STATE_ERR_OVERFLOW;
    lk_u64 interval = frequency / 20u;
    if (!interval) return KEYPROBE_STATE_ERR_ARG;
    result->started = now; result->deadline = deadline;

    if (emit_ok(ops, KEYPROBE_BEGIN, now, frequency, window))
        return KEYPROBE_STATE_ERR_PMSG;

    lk_u32 pressed = 0, raw = 0;
    if (ops->sample(ops->ctx, &pressed, &raw)) return KEYPROBE_STATE_ERR_SAMPLE;
    ++result->polls; result->last_pressed = pressed; result->last_raw = raw;
    if (emit_ok(ops, KEYPROBE_RESULT, raw, pressed, 0)) return KEYPROBE_STATE_ERR_PMSG;

    struct lk_key_auth auth;
    lk_key_auth_init(&auth, LK_KEY_UP, now, frequency / 50u, window);
    /* Seed the official edge detector with the initial sample.  A release
     * here arms only after debounce; a held key at boot stays unarmed. */
    (void)lk_key_auth_update(&auth, pressed, now);
    lk_u32 previous = pressed;
    lk_u64 next = now + interval;
    for (;;) {
        now = ops->ticks(ops->ctx);
        if (now < result->last_ticks) return KEYPROBE_STATE_ERR_COUNTER;
        if (now > deadline + frequency) return KEYPROBE_STATE_ERR_COUNTER;
        result->last_ticks = now;
        if (now >= deadline) {
            if (emit_ok(ops, KEYPROBE_TIMEOUT, now, result->polls, 0))
                return KEYPROBE_STATE_ERR_PMSG;
            result->state = KEYPROBE_STATE_TIMEOUT;
            return KEYPROBE_STATE_TIMEOUT;
        }
        if (result->polls >= max_polls)
            return KEYPROBE_STATE_ERR_BUDGET;
        if (ops->sample(ops->ctx, &pressed, &raw)) return KEYPROBE_STATE_ERR_SAMPLE;
        ++result->polls; result->last_pressed = pressed; result->last_raw = raw;
        if (pressed != previous) {
            unsigned char st = pressed ? KEYPROBE_PRESSED : KEYPROBE_RELEASED;
            if (emit_ok(ops, st, now, raw, pressed)) return KEYPROBE_STATE_ERR_PMSG;
            previous = pressed;
        }
        int r = lk_key_auth_update(&auth, pressed, now);
        if (r == 1) {
            if (emit_ok(ops, KEYPROBE_CONFIRMED, now, raw, result->polls))
                return KEYPROBE_STATE_ERR_PMSG;
            result->state = KEYPROBE_STATE_CONFIRMED;
            return KEYPROBE_STATE_CONFIRMED;
        }
        if (r == -1) {
            if (emit_ok(ops, KEYPROBE_TIMEOUT, now, result->polls, 0))
                return KEYPROBE_STATE_ERR_PMSG;
            result->state = KEYPROBE_STATE_TIMEOUT;
            return KEYPROBE_STATE_TIMEOUT;
        }
        if (r == -2) return KEYPROBE_STATE_ERR_SAMPLE;

        /* Bounded wait for the next 50 ms sample.  The spin count is
         * independent of CNTPCT and cannot overflow. */
        lk_u64 spins = 0;
        for (;;) {
            lk_u64 c = ops->ticks(ops->ctx);
            if (c < now) return KEYPROBE_STATE_ERR_COUNTER;
            if (c >= next) break;
            if (++spins >= max_spin) return KEYPROBE_STATE_ERR_BUDGET;
#ifdef __aarch64__
            __asm__ volatile("yield");
#else
            __asm__ volatile("" ::: "memory");
#endif
        }
        if (next > limit - interval) return KEYPROBE_STATE_ERR_OVERFLOW;
        next += interval;
        now = ops->ticks(ops->ctx);
        if (now > deadline + frequency) return KEYPROBE_STATE_ERR_COUNTER;
    }
}

#ifndef LK_KEYPROBE_HOST_TEST
struct hw_ctx { struct chopin_keypad kp; };

static int hw_sample(void *ctx, lk_u32 *pressed, lk_u32 *raw)
{
    struct hw_ctx *h = ctx;
    return chopin_keypad_sample(&h->kp, pressed, raw);
}
static lk_u64 hw_ticks(void *ctx) { (void)ctx; return lk_cpu_ticks(); }
static int hw_emit(void *ctx, unsigned char stage, lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d)
{
    (void)ctx;
    lk_u64 p[4] = {a, b, c, d};
    return lk_pmsg_diag_emit_verified(stage, lk_cpu_ticks(), p, sizeof(p));
}

int lk_platform_keyprobe_run(const struct lk_fdt *tree)
{
    struct hw_ctx h;
    if (chopin_keypad_init(&h.kp, tree)) {
        (void)hw_emit(&h, KEYPROBE_REFUSED, 1, 0, 0, 0);
        lk_terminal_key_refused();
    }
    struct lk_keyprobe_ops ops = {.ctx = &h, .sample = hw_sample,
                                   .ticks = hw_ticks, .emit = hw_emit};
    struct lk_keyprobe_result result;
    int rc = lk_keyprobe_engine_run(&ops, lk_cpu_counter_frequency(),
                                    KEYPROBE_HW_MAX_SPIN, KEYPROBE_MAX_POLLS, &result);
    if (rc == KEYPROBE_STATE_CONFIRMED) {
#ifdef LK_M20H_KEYAUTH_WDT
        return 0;  /* engine already emitted the single confirmed record */
#else
        lk_terminal_key_confirmed();
#endif
    }
    if (rc == KEYPROBE_STATE_TIMEOUT) {
        (void)hw_emit(&h, KEYPROBE_TIMEOUT, result.last_ticks, result.polls, 0, 0);
        lk_terminal_key_timeout();
    }
    (void)hw_emit(&h, KEYPROBE_REFUSED, (lk_u64)(long)rc, result.last_ticks,
                  result.polls, result.last_pressed);
    lk_terminal_key_refused();
}

#endif
