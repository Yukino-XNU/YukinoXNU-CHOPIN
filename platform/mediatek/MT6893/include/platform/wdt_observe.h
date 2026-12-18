#pragma once
#include <lk/types.h>

#define P20_OBS_HEARTBEAT 0x57u
#define P20_OBS_END 0x58u
#define P20_OBS_REFUSED 0x59u
#define P20_OBS_STATS 0x63u

struct lk_wdt_observe_cfg {
    lk_u64 start;        /* deadline origin: immediately after verified BEGIN/arm */
    lk_u64 written_at;
    lk_u64 barrier_at;
    lk_u64 frequency;
    lk_u32 attempts, completed;
    lk_u64 max_polls, max_equal;
    lk_u64 budget_s, heartbeat_s;
};
struct lk_wdt_observe_ops {
    void *ctx;
    lk_u64 (*ticks)(void *ctx);
    int (*emit)(void *ctx, unsigned char stage, lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d);
};
struct lk_wdt_observe_result {
    int status;          /* 1 END, negative refused */
    lk_u32 polls, equal, equal_run;
    lk_u64 last, deadline;
};
int lk_wdt_observe_run(const struct lk_wdt_observe_ops *ops,
                       const struct lk_wdt_observe_cfg *cfg,
                       struct lk_wdt_observe_result *result);
