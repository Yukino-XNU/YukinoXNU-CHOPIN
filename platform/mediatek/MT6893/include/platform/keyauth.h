#pragma once
#include <lk/memu.h>
#include <lk/types.h>

/* M20f: official-edge-detector compatible authorization state machine.
 * It performs no MMIO and no watchdog write.  A sample source (read-only key
 * backend once hardware evidence exists) is supplied by the caller. */
struct lk_key_auth {
    struct lk_key_edges edges;
    lk_u64 deadline;
    lk_u32 target;
    int initialized;
    int confirmed;
    int expired;
    int failed;
    unsigned press_seen, stable;
};

/* target is one of LK_KEY_POWER/UP/DOWN; debounce/deadline in CNTPCT ticks. */
void lk_key_auth_init(struct lk_key_auth *a, lk_u32 target, lk_u64 now,
                      lk_u64 debounce, lk_u64 timeout);
/* Returns 1 only for a new, debounced edge of target after a release;
 * 0 for no event; -1 timeout; -2 invalid sample; -3 already confirmed. */
int lk_key_auth_update(struct lk_key_auth *a, lk_u32 pressed, lk_u64 now);

#ifdef LK_M20F_QEMU_SELFTEST
void lk_keyauth_qemu_selftest(void);
#endif
