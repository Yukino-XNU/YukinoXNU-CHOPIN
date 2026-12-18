#pragma once
#include <lk/types.h>
struct lk_fdt;

#define SVC_ARM 0x64u
#define SVC_KICK_BEGIN 0x65u
#define SVC_KICK_RETURNED 0x66u
#define SVC_KICK_BARRIER 0x67u
#define SVC_HEARTBEAT 0x68u
#define SVC_STATS 0x69u
#define SVC_END 0x6Au
#define SVC_REFUSED 0x6Bu
#define SVC_BOOTREASON 0x62u

struct lk_wdt_service_io {
    void *ctx;
    int (*read32)(void *ctx, lk_u64 address, lk_u32 *value);
    int (*write32)(void *ctx, lk_u64 address, lk_u32 value);
    lk_u64 (*ticks)(void *ctx);
    int (*emit)(void *ctx, unsigned char stage, lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d);
};
struct lk_wdt_service_cfg {
    lk_u64 base, frequency, start;
    lk_u32 budget_s, interval_s, heartbeat_s, max_kicks;
    lk_u64 max_polls, max_equal;
};
struct lk_wdt_service_result {
    int status;
    lk_u64 start, deadline, last;
    lk_u32 kicks, attempts, completed, polls, equal;
};
int lk_platform_wdt_service_run(const struct lk_fdt *tree);
int lk_wdt_service_run(const struct lk_wdt_service_io *io,
                       const struct lk_wdt_service_cfg *cfg,
                       struct lk_wdt_service_result *result);
