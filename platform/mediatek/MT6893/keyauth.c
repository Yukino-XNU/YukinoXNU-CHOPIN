#include <platform/keyauth.h>

void lk_key_auth_init(struct lk_key_auth *a, lk_u32 target, lk_u64 now,
                      lk_u64 debounce, lk_u64 timeout)
{
    if (!a) return;
    *a = (struct lk_key_auth){0};
    a->target = target;
    a->deadline = now + timeout;
    a->initialized = 1;
    lk_key_edges_init(&a->edges, debounce);
}

int lk_key_auth_update(struct lk_key_auth *a, lk_u32 pressed, lk_u64 now)
{
    if (!a || !a->initialized) return -2;
    if (a->confirmed) return -3;
    if (a->expired) return -1;
    if (now >= a->deadline) { a->expired = 1; return -1; }
    if (pressed & ~7U) {
        /* Feed the official invalid-sample path: it discards arm state and
         * cannot manufacture a press. */
        (void)lk_key_edges_update(&a->edges, ~0U, now);
        a->failed = 1;
        return -2;
    }
    unsigned prev_down = (a->stable & a->target) ? 1U : 0U;
    enum lk_memu_key e = lk_key_edges_update(&a->edges, pressed, now);
    unsigned now_down = (a->edges.stable & a->target) ? 1U : 0U;
    a->stable = a->edges.stable;
    a->failed = 0;
    if (e != LK_MEMU_NONE && pressed == a->target && now_down) a->press_seen = 1;
    /* Confirmation requires the complete release->press->release sequence. */
    if (a->press_seen && prev_down && !now_down) {
        a->confirmed = 1;
        return 1;
    }
    return 0;
}

#ifdef LK_M20F_QEMU_SELFTEST
#include <lk/pmsg_diag.h>
#include <lk/cpu.h>
#define M20F_STAGE 0x5Au
static void kq_emit(lk_u32 scenario, int result)
{
    lk_u64 p[4] = {scenario, (lk_u64)(long)result, 0, 0};
    (void)lk_pmsg_diag_emit_verified(M20F_STAGE, lk_cpu_ticks(), p, sizeof(p));
}
void lk_keyauth_qemu_selftest(void)
{
    struct lk_key_auth a; const lk_u64 d=1000;
    lk_key_auth_init(&a, LK_KEY_POWER, 0, d, 1000000);
    lk_key_auth_update(&a,0,1); lk_key_auth_update(&a,0,d+2);
    int r = lk_key_auth_update(&a,LK_KEY_POWER,d+20000);
    r = lk_key_auth_update(&a,LK_KEY_POWER,d+40000);
    if (!a.confirmed) { lk_key_auth_update(&a,0,d+60000); r = lk_key_auth_update(&a,0,d+80000); }
    kq_emit(1, r == 1 ? 1 : -1);

    lk_key_auth_init(&a, LK_KEY_POWER, 0, d, 1000000);
    lk_key_auth_update(&a,LK_KEY_POWER,1);
    lk_key_auth_update(&a,LK_KEY_POWER,d+2);
    kq_emit(2, a.confirmed ? -1 : 2);

    lk_key_auth_init(&a, LK_KEY_POWER, 0, d, 1000000);
    lk_key_auth_update(&a,0,1); lk_key_auth_update(&a,0,d+2);
    for (int i=0;i<20;i++) lk_key_auth_update(&a,(i&1)?LK_KEY_POWER:0,d+1000+i*10);
    kq_emit(3, a.confirmed ? -1 : 3);

    lk_key_auth_init(&a, LK_KEY_POWER, 0, d, 1000000);
    lk_key_auth_update(&a,0,1); lk_key_auth_update(&a,0,d+2);
    kq_emit(4, lk_key_auth_update(&a,0x80,d+20000) == -2 ? 4 : -1);

    lk_key_auth_init(&a, LK_KEY_POWER, 0, d, 1000000);
    kq_emit(5, lk_key_auth_update(&a,LK_KEY_POWER,1000000) == -1 ? 5 : -1);
}
#endif
