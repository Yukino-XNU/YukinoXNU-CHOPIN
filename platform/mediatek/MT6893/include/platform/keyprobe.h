#pragma once
#include <lk/fdt.h>
#include <lk/types.h>

#define KEYPROBE_BEGIN 0x5Bu
#define KEYPROBE_RESULT 0x5Cu
#define KEYPROBE_RELEASED 0x5Du
#define KEYPROBE_PRESSED 0x5Eu
#define KEYPROBE_CONFIRMED 0x5Fu
#define KEYPROBE_TIMEOUT 0x60u
#define KEYPROBE_REFUSED 0x61u

#define KEYPROBE_WINDOW_S 10u
#define KEYPROBE_POLL_MS 50u
#define KEYPROBE_MAX_POLLS 512u
#define KEYPROBE_HW_MAX_SPIN 2000000000ull

struct lk_keyprobe_ops {
    void *ctx;
    int (*sample)(void *ctx, lk_u32 *pressed, lk_u32 *raw_mem1);
    lk_u64 (*ticks)(void *ctx);
    int (*emit)(void *ctx, unsigned char stage, lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d);
};

enum lk_keyprobe_state {
    KEYPROBE_STATE_CONFIRMED = 1,
    KEYPROBE_STATE_TIMEOUT = 2,
    KEYPROBE_STATE_REFUSED = 3,
    KEYPROBE_STATE_ERR_ARG = -1,
    KEYPROBE_STATE_ERR_IO = -2,
    KEYPROBE_STATE_ERR_COUNTER = -3,
    KEYPROBE_STATE_ERR_BUDGET = -4,
    KEYPROBE_STATE_ERR_PMSG = -5,
    KEYPROBE_STATE_ERR_OVERFLOW = -6,
    KEYPROBE_STATE_ERR_SAMPLE = -7,
};

struct lk_keyprobe_result {
    int state;
    int reason;
    lk_u32 polls, last_pressed, last_raw;
    lk_u64 started, deadline, last_ticks;
};

int lk_keyprobe_engine_run(const struct lk_keyprobe_ops *ops, lk_u64 frequency,
                           lk_u64 max_spin, lk_u32 max_polls,
                           struct lk_keyprobe_result *result);
int lk_platform_keyprobe_run(const struct lk_fdt *tree);
