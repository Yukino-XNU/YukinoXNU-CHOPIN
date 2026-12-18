#include <platform/wdt_oneshot.h>
#include <platform/wdt_observe.h>
#include <platform/wdt_renew.h>
#include <platform/watchdog.h>
#include <lk/cpu.h>
#include <lk/pmsg_diag.h>
#include <lk/memory_map.h>
#include <lk/terminal.h>

#define P20_ARM 0x53u
#define P20_BEGIN 0x54u
#define P20_RETURNED 0x55u
#define P20_BARRIER 0x56u
#define P20_HEARTBEAT 0x57u
#define P20_END 0x58u
#define P20_REFUSED 0x59u
#define P20_BOOTREASON 0x62u
#ifdef LK_CHOPIN_QEMU_WDT_ONESHOT_SHORT
#define P20_BUDGET_S 12u
#else
#define P20_BUDGET_S 45u
#endif
#define P20_HEARTBEAT_S 5u

struct p20_io { volatile lk_u32 *write_target; };

static int p20_emit(unsigned char stage, lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d)
{
    lk_u64 p[4] = {a, b, c, d};
    return lk_pmsg_diag_emit_verified(stage, lk_cpu_ticks(), p, sizeof(p));
}

static int p20_write(void *ctx, lk_u64 address, lk_u32 value)
{
    struct p20_io *io = ctx;
    volatile lk_u32 *target = io->write_target;
    if (!target) target = (volatile lk_u32 *)(lk_uptr)address;
#ifdef LK_CHOPIN_QEMU_WDT_ONESHOT_STR_ABORT
    target = (volatile lk_u32 *)(lk_uptr)0x100000000ull;
#endif
    *target = value;  /* the only TOPRGU store in this path; STR instruction */
    return 0;
}

/* Read-only MMIO helpers use a separate callback: they never write. */
struct p20_rd { lk_u64 base; };
static int p20_mmio_read(void *ctx, lk_u64 address, lk_u32 *value)
{
    struct p20_rd *rd = ctx;
    (void)rd;
#ifdef LK_CHOPIN_QEMU_WDT_ONESHOT_SIM
    switch ((lk_u32)(address - LK_WDT_RENEW_BASE)) {
    case LK_WDT_RENEW_MODE: *value = 0x7Du; return 0;
    case LK_WDT_RENEW_LENGTH: *value = 0xF000u; return 0;
    case LK_WDT_RENEW_STATUS: *value = 0u; return 0;
    default: *value = 0xFFFFFFFFu; return 0;
    }
#endif
    *value = *(volatile lk_u32 *)(lk_uptr)address;
    return 0;
}
static void p20_bootreason_diag(const struct lk_fdt *tree)
{
    const unsigned char *ba = 0;
    lk_u32 len = 0;
    lk_u64 present = 0, found = 0, reason = 0;
    if (!lk_fdt_chosen_property(tree, "bootargs", &ba, &len) && ba) {
        present = 1;
        static const char key[] = "androidboot.bootreason=";
        for (lk_u32 i = 0; i + sizeof(key) - 1 <= len; ++i) {
            lk_u32 j = 0;
            while (j + 1 < sizeof(key) && ba[i + j] == (unsigned char)key[j]) ++j;
            if (j + 1 == sizeof(key)) {
                found = 1;
                for (lk_u32 k = 0; k < 8; ++k) {
                    unsigned char c = ba[i + sizeof(key) - 1 + k];
                    if (!c || c == ' ') break;
                    reason |= (lk_u64)c << (8 * k);
                }
                break;
            }
        }
    }
    (void)p20_emit(P20_BOOTREASON, present, len, found, reason);
}


struct p20_obs_ctx {
    lk_u64 barrier_at;
#ifdef LK_CHOPIN_QEMU_WDT_OBS_EQUAL
    unsigned equal_left;
#endif
};
static lk_u64 p20_obs_ticks(void *ctx)
{
    struct p20_obs_ctx *o = ctx;
#ifdef LK_CHOPIN_QEMU_WDT_OBS_EQUAL
    if (o->equal_left) { --o->equal_left; return o->barrier_at; }
#endif
    (void)o;
    return lk_cpu_ticks();
}
static int p20_obs_emit(void *ctx, unsigned char stage, lk_u64 a, lk_u64 b,
                        lk_u64 c, lk_u64 d)
{
    (void)ctx;
    return p20_emit(stage, a, b, c, d);
}
int lk_platform_wdt_oneshot_run(const struct lk_fdt *tree)
{
    if (!tree) { lk_terminal_oneshot_refused(); }
    struct lk_memory_range range[1] = {{0,0}};
    lk_u32 count = 0;
    if (lk_fdt_root_resources(tree, "mediatek,toprgu", LK_WDT_RENEW_BASE,
                              range, 1, &count) || count != 1 ||
        range[0].base != LK_WDT_RENEW_BASE || range[0].size < 0x10) {
        (void)p20_emit(P20_REFUSED, 1, range[0].base, 0, 0);
        lk_terminal_oneshot_refused();
    }
    lk_u64 base = range[0].base;

#ifdef LK_M20J_KEY_GATED_WDT
    /* Key confirmation is the authorization.  bootreason is diagnostic only
     * for this dedicated path; it is never a substitute for a key event. */
    p20_bootreason_diag(tree);
#else
#ifndef LK_CHOPIN_QEMU_WDT_ONESHOT_SIM
    /* Legacy automatic path: keep its conservative boot-reason gate. */
    const unsigned char *bootargs = 0;
    lk_u32 bootargs_len = 0;
    if (lk_fdt_chosen_property(tree, "bootargs", &bootargs, &bootargs_len) ||
        !bootargs || bootargs_len < 24) {
        (void)p20_emit(P20_REFUSED, 8, 0, 0, 0);
        lk_terminal_oneshot_refused();
    }
    static const char want[] = "androidboot.bootreason=reboot";
    int found = 0;
    for (lk_u32 i = 0; i + sizeof(want) - 1 <= bootargs_len; ++i) {
        lk_u32 j = 0;
        while (j + 1 < sizeof(want) && bootargs[i + j] == (unsigned char)want[j]) ++j;
        if (j + 1 == sizeof(want)) { found = 1; break; }
    }
    if (!found) {
        (void)p20_emit(P20_REFUSED, 9, bootargs_len, 0, 0);
        lk_terminal_oneshot_refused();
    }
#endif
#endif

    struct p20_rd rd = {.base = base};
    lk_u64 now = lk_cpu_ticks();
    lk_u64 freq = lk_cpu_counter_frequency();
    if (!freq) { (void)p20_emit(P20_REFUSED, 2, now, 0, 0); lk_terminal_oneshot_refused(); }

    /* Strict runtime re-confirmation: known M18 configuration only. */
    lk_u32 mode = 0, length = 0, status = 0;
    if (p20_mmio_read(&rd, base + LK_WDT_RENEW_MODE, &mode) ||
        p20_mmio_read(&rd, base + LK_WDT_RENEW_LENGTH, &length) ||
        p20_mmio_read(&rd, base + LK_WDT_RENEW_STATUS, &status) ||
        mode != 0x7Du || length != 0xF000u || status != 0u) {
        (void)p20_emit(P20_REFUSED, 3, base, ((lk_u64)mode << 32) | length, status);
        lk_terminal_oneshot_refused();
    }
    lk_u64 c0 = lk_cpu_ticks();
    lk_u64 c1 = c0;
    for (lk_u32 i = 0; i < 100000u && c1 <= c0; ++i) c1 = lk_cpu_ticks();
    if (c1 <= c0 || c1 - c0 > freq) {
        (void)p20_emit(P20_REFUSED, 4, c0, c1, freq);
        lk_terminal_oneshot_refused();
    }

    if (p20_emit(P20_ARM, base + LK_WDT_RENEW_RST, LK_WDT_RENEW_RST_RELOAD,
                 P20_BUDGET_S, 1)) lk_terminal_oneshot_refused();

    struct p20_io io = {.write_target = (volatile lk_u32 *)(lk_uptr)(base + LK_WDT_RENEW_RST)};
    /* The engine is used for its strict read-only arm and attempt accounting;
     * the actual store is below, after the verified BEGIN record. */
    struct lk_wdt_renew_io wio = {.context = &io, .read32 = p20_mmio_read,
                                  .write32 = p20_write};
    struct lk_wdt_renew engine;
    if (lk_wdt_renew_init(&engine, &wio, base, freq, now, 10, 1, P20_BUDGET_S) ||
        lk_wdt_renew_oneshot_arm(&engine, now)) {
        (void)p20_emit(P20_REFUSED, 5, base, 0, 0);
        lk_terminal_oneshot_refused();
    }

    if (p20_emit(P20_BEGIN, base + LK_WDT_RENEW_RST, LK_WDT_RENEW_RST_RELOAD, 1,
                 1)) {
        lk_terminal_oneshot_refused(); /* zero write: BEGIN failed */
    }

    int rc = lk_wdt_renew_oneshot_tick(&engine, now);
    if (rc != LK_WDT_RENEW_KICKED) {
        (void)p20_emit(P20_REFUSED, 6, rc, engine.attempts, engine.completed);
        lk_terminal_oneshot_refused();
    }
    lk_u64 written_at = lk_cpu_ticks();
    if (p20_emit(P20_RETURNED, written_at, engine.attempts, engine.completed, 0))
        lk_terminal_oneshot_refused();
    __asm__ volatile("dsb sy" ::: "memory");
    lk_u64 barrier_at = lk_cpu_ticks();
    if (p20_emit(P20_BARRIER, barrier_at, barrier_at - written_at, engine.attempts,
                 engine.completed)) lk_terminal_oneshot_refused();

    struct p20_obs_ctx octx = { .barrier_at = barrier_at,
#ifdef LK_CHOPIN_QEMU_WDT_OBS_EQUAL
        .equal_left = 3
#endif
    };
    struct lk_wdt_observe_ops oops = {.ctx = &octx, .ticks = p20_obs_ticks,
                                      .emit = p20_obs_emit};
    struct lk_wdt_observe_cfg ocfg = {.start = now, .written_at = written_at,
        .barrier_at = barrier_at, .frequency = freq,
        .attempts = engine.attempts, .completed = engine.completed,
        .max_polls = 2000000000ull, .max_equal = 1000000ull,
        .budget_s = P20_BUDGET_S, .heartbeat_s = P20_HEARTBEAT_S};
    struct lk_wdt_observe_result ores;
    int orc = lk_wdt_observe_run(&oops, &ocfg, &ores);
    (void)p20_emit(P20_OBS_STATS, ores.polls, ores.equal, ores.last, ores.deadline);
    if (orc != 1) lk_terminal_oneshot_refused();
    lk_terminal_oneshot_end();
}
