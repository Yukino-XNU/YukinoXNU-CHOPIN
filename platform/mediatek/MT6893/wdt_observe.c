#include <platform/wdt_observe.h>

static int obs_emit(const struct lk_wdt_observe_ops *o, unsigned char stage,
                    lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d)
{
    return o->emit(o->ctx, stage, a, b, c, d);
}

int lk_wdt_observe_run(const struct lk_wdt_observe_ops *ops,
                       const struct lk_wdt_observe_cfg *cfg,
                       struct lk_wdt_observe_result *result)
{
    if (!ops || !ops->ticks || !ops->emit || !cfg || !result ||
        !cfg->frequency || cfg->frequency > 1000000000ull ||
        !cfg->budget_s || !cfg->heartbeat_s || !cfg->max_polls || !cfg->max_equal)
        return -1;
    *result = (struct lk_wdt_observe_result){0};
    const lk_u64 limit = ~(lk_u64)0;
    if (cfg->frequency > limit / cfg->budget_s) return -2;
    lk_u64 window = cfg->budget_s * cfg->frequency;
    if (cfg->start > limit - window) return -2;
    lk_u64 deadline = cfg->start + window;
    if (deadline > limit - cfg->frequency) return -2;
    lk_u64 deadline_guard = deadline + cfg->frequency;
    if (cfg->heartbeat_s > limit / cfg->frequency) return -2;
    lk_u64 hb = cfg->heartbeat_s * cfg->frequency;
    if (cfg->start > limit - hb) return -2;
    lk_u64 next_hb = cfg->start + hb;
    result->deadline = deadline;
    result->last = cfg->barrier_at;

    for (;;) {
        lk_u64 c = ops->ticks(ops->ctx);
        if (c < result->last) {
            (void)obs_emit(ops, P20_OBS_REFUSED, 7, c, result->last, deadline);
            return -7;
        }
        if (c > deadline_guard) {
            (void)obs_emit(ops, P20_OBS_REFUSED, 8, c, result->last, deadline);
            return -8;
        }
        if (c == result->last) {
            /* Equal reads are legal; consume a separate no-progress budget.
             * They never update last and never reset the global poll budget. */
            ++result->equal;
            ++result->equal_run;
            ++result->polls;
            if (result->equal_run >= cfg->max_equal) {
                (void)obs_emit(ops, P20_OBS_REFUSED, 11, c, result->polls,
                               result->equal_run);
                return -11;
            }
            if (result->polls >= cfg->max_polls) {
                (void)obs_emit(ops, P20_OBS_REFUSED, 10, c, result->polls,
                               deadline);
                return -10;
            }
#ifdef __aarch64__
    #ifdef __aarch64__
        __asm__ volatile("yield");
#else
        __asm__ volatile("" ::: "memory");
#endif
#else
            __asm__ volatile("" ::: "memory");
#endif
            continue;
        }
        /* Strict progress from here. */
        result->last = c;
        result->equal_run = 0;
        ++result->polls;
        if (result->polls >= cfg->max_polls) {
            (void)obs_emit(ops, P20_OBS_REFUSED, 10, c, result->polls, deadline);
            return -10;
        }
        if (c >= deadline) {
            if (obs_emit(ops, P20_OBS_END, c - cfg->start, cfg->attempts,
                         cfg->completed, 0))
                return -5;
            return 1;
        }
        if (c >= next_hb) {
            if (obs_emit(ops, P20_OBS_HEARTBEAT, c, c - cfg->written_at,
                         cfg->attempts, cfg->completed))
                return -5;
            if (next_hb > limit - hb) return -2;
            next_hb += hb;
        }
#ifdef __aarch64__
        __asm__ volatile("yield");
#else
        __asm__ volatile("" ::: "memory");
#endif
    }
}
