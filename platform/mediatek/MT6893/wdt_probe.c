#include <platform/wdt_probe.h>
#include <platform/watchdog.h>
#include <lk/cpu.h>
#include <lk/pmsg_diag.h>
#include <lk/memory_map.h>

/* Read-only TOPRGU probe.  It never writes MODE/LENGTH/RST/SWRST or any other
 * MMIO register; it only reads the three registers whose downstream read
 * semantics are plain ioread32 (WDT_STATUS is cleared by a MODE write, not by
 * a read).  Every MMIO read is preceded by a verified PMSG BEGIN record. */

#define P17_TIMER_BEGIN 0x47u
#define P17_TIMER_RESULT 0x48u
#define P17_WDT_BEGIN 0x49u
#define P17_MODE_BEGIN 0x4Au
#define P17_MODE_RESULT 0x4Bu
#define P17_LENGTH_BEGIN 0x4Cu
#define P17_LENGTH_RESULT 0x4Du
#define P17_STATUS_BEGIN 0x4Eu
#define P17_STATUS_RESULT 0x4Fu
#define P17_COMPLETE 0x50u
#define P17_REFUSED 0x51u

static int p17_emit(unsigned char stage, lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d)
{
    lk_u64 payload[4] = {a, b, c, d};
    return lk_pmsg_diag_emit_verified(stage, lk_cpu_ticks(), payload, sizeof(payload));
}

static int p17_read32(lk_u64 address, lk_u32 *out)
{
    if (!out || (address & 3)) return -1;
#ifdef LK_CHOPIN_QEMU_WDT_FAULT_MODE
    if (address == MT6893_TOPRGU_BASE + MT6893_WDT_MODE) *(volatile lk_u32 *)(lk_uptr)0 = 0;
#endif
#ifdef LK_CHOPIN_QEMU_WDT_FAULT_LENGTH
    if (address == MT6893_TOPRGU_BASE + MT6893_WDT_LENGTH) *(volatile lk_u32 *)(lk_uptr)0 = 0;
#endif
#ifdef LK_CHOPIN_QEMU_WDT_FAULT_STATUS
    if (address == MT6893_TOPRGU_BASE + MT6893_WDT_STATUS) *(volatile lk_u32 *)(lk_uptr)0 = 0;
#endif
#ifdef LK_CHOPIN_QEMU_WDT_PROBE_SIM
    if (address == MT6893_TOPRGU_BASE + MT6893_WDT_MODE) { *out = 0x7Du; return 0; }
    if (address == MT6893_TOPRGU_BASE + MT6893_WDT_LENGTH) { *out = 0xFFE0u; return 0; }
    if (address == MT6893_TOPRGU_BASE + MT6893_WDT_STATUS) { *out = 6u; return 0; }
#endif
    *out = *(volatile lk_u32 *)(lk_uptr)address;
    return 0;
}

static int p17_begin(unsigned char stage, lk_u64 address, lk_u32 offset)
{
#ifdef LK_CHOPIN_QEMU_WDT_BEGIN_FAIL
    if (stage == P17_MODE_BEGIN) return -5;
#endif
    return p17_emit(stage, address, offset, 0, 0);
}

#ifdef LK_M20_QEMU_SELFTEST
static void m20_selftest(void);
#endif
int lk_platform_wdt_readonly_probe(const struct lk_fdt *tree)
{
    if (!tree) return -1;
    struct lk_memory_range range[1] = {{0, 0}};
    lk_u32 count = 0;
    int rc = lk_fdt_root_resources(tree, "mediatek,toprgu", MT6893_TOPRGU_BASE, range, 1, &count);
    if (rc || count != 1 ||
        range[0].base != MT6893_TOPRGU_BASE ||
        range[0].size < 0x10 || (range[0].base & 3)) {
        (void)p17_emit(P17_REFUSED, 1, rc, range[0].base, range[0].size);
        return -1;
    }
    lk_u64 base = range[0].base;
    if (p17_emit(P17_TIMER_BEGIN, base, 0, 0, 0)) return -1;
    lk_u64 el, frq, c0, c1, v0, v1;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frq));
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(c0));
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v0));
    if (p17_emit(P17_WDT_BEGIN, base, 0, 0, 0)) return -1;

    lk_u32 mode = 0, length = 0, status = 0;
    if (p17_begin(P17_MODE_BEGIN, base, MT6893_WDT_MODE)) return -1;
    if (p17_read32(base + MT6893_WDT_MODE, &mode)) { (void)p17_emit(P17_REFUSED, 2, base, MT6893_WDT_MODE, 0); return -1; }
    if (p17_emit(P17_MODE_RESULT, base + MT6893_WDT_MODE, MT6893_WDT_MODE, mode, lk_cpu_ticks())) return -1;

    if (p17_begin(P17_LENGTH_BEGIN, base, MT6893_WDT_LENGTH)) return -1;
    if (p17_read32(base + MT6893_WDT_LENGTH, &length)) { (void)p17_emit(P17_REFUSED, 3, base, MT6893_WDT_LENGTH, 0); return -1; }
    if (p17_emit(P17_LENGTH_RESULT, base + MT6893_WDT_LENGTH, MT6893_WDT_LENGTH, length, lk_cpu_ticks())) return -1;

    if (p17_begin(P17_STATUS_BEGIN, base, MT6893_WDT_STATUS)) return -1;
    if (p17_read32(base + MT6893_WDT_STATUS, &status)) { (void)p17_emit(P17_REFUSED, 4, base, MT6893_WDT_STATUS, 0); return -1; }
    if (p17_emit(P17_STATUS_RESULT, base + MT6893_WDT_STATUS, MT6893_WDT_STATUS, status, lk_cpu_ticks())) return -1;

    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(c1));
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v1));
    if (p17_emit(P17_TIMER_RESULT, el, frq, c1 - c0, v1 - v0)) return -1;
    if (c1 <= c0 || !frq) {
        (void)p17_emit(P17_REFUSED, 5, c0, c1, frq);
        return -1;
    }
    if (mode == 0xFFFFFFFFu && length == 0xFFFFFFFFu && status == 0xFFFFFFFFu) {
        (void)p17_emit(P17_REFUSED, 6, mode, length, status);
        return -1;
    }
    if (p17_emit(P17_COMPLETE, base, mode, length, status)) return -1;
#ifdef LK_M20_QEMU_SELFTEST
    m20_selftest();
#endif
    return 0;
}

#ifdef LK_M20_QEMU_SELFTEST
#include <platform/wdt_renew.h>

#define M20_STAGE_RESULT 0x52u
struct m20_sim {
    lk_u32 mode, length, status;
    lk_u32 reads, writes;
    int read_fail;
};

static int m20_read(void *ctx, lk_u64 addr, lk_u32 *v)
{
    struct m20_sim *s = ctx;
    ++s->reads;
    if (s->read_fail) return -2;
    switch ((lk_u32)(addr - LK_WDT_RENEW_BASE)) {
    case LK_WDT_RENEW_MODE: *v = s->mode; return 0;
    case LK_WDT_RENEW_LENGTH: *v = s->length; return 0;
    case LK_WDT_RENEW_STATUS: *v = s->status; return 0;
    default: *v = 0xFFFFFFFFu; return 0;
    }
}
static int m20_write(void *ctx, lk_u64 addr, lk_u32 v)
{
    struct m20_sim *s = ctx;
    (void)addr; (void)v;
    ++s->writes;
    return 0;
}
static void m20_emit(lk_u32 scenario, int rc, lk_u32 kicks, lk_u32 writes)
{
    lk_u64 p[4] = {scenario, (lk_u64)(long)rc, kicks, writes};
    (void)lk_pmsg_diag_emit_verified(M20_STAGE_RESULT, lk_cpu_ticks(), p, sizeof(p));
}
static void m20_selftest(void)
{
    const lk_u64 hz = 13000000ull;
    struct m20_sim s;
    struct lk_wdt_renew_io io = {.context = &s, .read32 = m20_read, .write32 = m20_write};
    struct lk_wdt_renew r;
    int rc;

    /* 1: normal arm + two kicks then budget end; only RST writes. */
    s = (struct m20_sim){.mode = 0x7D, .length = 0xF000, .status = 0};
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 90);
    rc = lk_wdt_renew_arm(&r, 0);
    if (!rc) {
        lk_wdt_renew_tick(&r, 10 * hz);
        lk_wdt_renew_tick(&r, 20 * hz);
        rc = lk_wdt_renew_tick(&r, 90 * hz);
    }
    m20_emit(1, rc, r.kicks, s.writes);

    /* 2: read fault (Data Abort analogue) refuses without writes. */
    s = (struct m20_sim){.mode = 0x7D, .length = 0xF000, .read_fail = 1};
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 90);
    rc = lk_wdt_renew_arm(&r, 0);
    m20_emit(2, rc, r.kicks, s.writes);

    /* 3: wrong address refused with zero MMIO. */
    s = (struct m20_sim){0};
    rc = lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE + 4, hz, 0, 10, 8, 90);
    m20_emit(3, rc, r.kicks, s.writes);

    /* 4: disabled watchdog refused. */
    s = (struct m20_sim){.mode = 0, .length = 0xF000};
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 90);
    rc = lk_wdt_renew_arm(&r, 0);
    m20_emit(4, rc, r.kicks, s.writes);

    /* 5: budget end before next kick. */
    s = (struct m20_sim){.mode = 0x7D, .length = 0xF000};
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 2);
    lk_wdt_renew_arm(&r, 0);
    lk_wdt_renew_tick(&r, 1 * hz);
    rc = lk_wdt_renew_tick(&r, 2 * hz);
    m20_emit(5, rc, r.kicks, s.writes);

    /* 6: max-kick bound stops with exactly two RST writes. */
    s = (struct m20_sim){.mode = 0x7D, .length = 0xF000};
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 1, 2, 10);
    lk_wdt_renew_arm(&r, 0);
    lk_wdt_renew_tick(&r, 1 * hz);
    lk_wdt_renew_tick(&r, 2 * hz);
    rc = lk_wdt_renew_tick(&r, 3 * hz);
    m20_emit(6, rc, r.kicks, s.writes);
}
#undef M20_STAGE_RESULT
#endif
