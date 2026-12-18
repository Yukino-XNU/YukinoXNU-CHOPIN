#pragma once
#include <lk/types.h>

#define LK_WDT_RENEW_MODE 0x00u
#define LK_WDT_RENEW_LENGTH 0x04u
#define LK_WDT_RENEW_RST 0x08u
#define LK_WDT_RENEW_STATUS 0x0Cu
#define LK_WDT_RENEW_MODE_EN (1u << 0)
#define LK_WDT_RENEW_MODE_DUAL_EN (1u << 6)
#define LK_WDT_RENEW_RST_RELOAD 0x1971u
#define LK_WDT_RENEW_BASE 0x10007000ull
#define LK_WDT_RENEW_MAX_TIMEOUT 31u
#define LK_WDT_RENEW_MAX_KICKS 16u
#define LK_WDT_RENEW_MAX_BUDGET 90u

enum lk_wdt_renew_state {
    LK_WDT_RENEW_OFF = 0,
    LK_WDT_RENEW_ACTIVE = 1,
    LK_WDT_RENEW_STOPPED = 2,
    LK_WDT_RENEW_REFUSED = 3,
    LK_WDT_RENEW_FAULT = 4,
};

enum lk_wdt_renew_result {
    LK_WDT_RENEW_OK = 0,
    LK_WDT_RENEW_KICKED = 1,
    LK_WDT_RENEW_IDLE = 2,
    LK_WDT_RENEW_BUDGET_END = 3,
    LK_WDT_RENEW_MAX_REACHED = 4,
    LK_WDT_RENEW_ERR_ARG = -1,
    LK_WDT_RENEW_ERR_STATE = -2,
    LK_WDT_RENEW_ERR_READ = -3,
    LK_WDT_RENEW_ERR_WRITE = -4,
    LK_WDT_RENEW_ERR_CONFIG = -5,
    LK_WDT_RENEW_ERR_EXHAUSTED = -6,
};

struct lk_wdt_renew_io {
    void *context;
    int (*read32)(void *context, lk_u64 address, lk_u32 *value);
    int (*write32)(void *context, lk_u64 address, lk_u32 value);
};

struct lk_wdt_renew {
    const struct lk_wdt_renew_io *io;
    lk_u64 base, frequency, start, deadline, next_kick;
    lk_u32 interval, max_kicks, kicks, attempts, completed, timeout_s, budget_s;
    lk_u32 mode, length, status;
    int state;
    int last_error;
};

int lk_wdt_renew_init(struct lk_wdt_renew *r, const struct lk_wdt_renew_io *io,
                      lk_u64 base, lk_u64 frequency, lk_u64 now,
                      lk_u32 interval_s, lk_u32 max_kicks, lk_u32 budget_s);
int lk_wdt_renew_arm(struct lk_wdt_renew *r, lk_u64 now);
int lk_wdt_renew_tick(struct lk_wdt_renew *r, lk_u64 now);
int lk_wdt_renew_oneshot_arm(struct lk_wdt_renew *r, lk_u64 now);
int lk_wdt_renew_oneshot_tick(struct lk_wdt_renew *r, lk_u64 now);
