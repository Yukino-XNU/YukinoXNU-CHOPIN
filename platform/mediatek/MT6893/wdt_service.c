#include <platform/wdt_service.h>
#include <platform/wdt_renew.h>

static int se(const struct lk_wdt_service_io *io, unsigned char st, lk_u64 a,
              lk_u64 b, lk_u64 c, lk_u64 d)
{
    return io->emit(io->ctx, st, a, b, c, d);
}

struct adapter_ctx { const struct lk_wdt_service_io *io; };
static struct adapter_ctx g_adapter;
int lk_wdt_service_read_adapter(void *, lk_u64, lk_u32 *);
int lk_wdt_service_write_adapter(void *, lk_u64, lk_u32);

static int service_kick(const struct lk_wdt_service_io *io,
                        const struct lk_wdt_service_cfg *cfg,
                        struct lk_wdt_renew *r, lk_u64 now,
                        struct lk_wdt_service_result *res)
{
    (void)cfg;
    lk_u32 mode = 0, length = 0, status = 0;
    if (io->read32(io->ctx, r->base + LK_WDT_RENEW_MODE, &mode) ||
        io->read32(io->ctx, r->base + LK_WDT_RENEW_LENGTH, &length) ||
        io->read32(io->ctx, r->base + LK_WDT_RENEW_STATUS, &status) ||
        mode != 0x7Du || length != 0xF000u || status != 0)
        return -3;
    if (se(io, SVC_KICK_BEGIN, r->base + LK_WDT_RENEW_RST,
           LK_WDT_RENEW_RST_RELOAD, r->attempts + 1, now))
        return -5;
    int rc = lk_wdt_renew_tick(r, now);
    if (rc != LK_WDT_RENEW_KICKED) return -4;
    lk_u64 returned = io->ticks(io->ctx);
    if (se(io, SVC_KICK_RETURNED, returned, r->attempts, r->completed,
           r->kicks)) return -5;
#ifdef __aarch64__
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    lk_u64 barrier = io->ticks(io->ctx);
    if (se(io, SVC_KICK_BARRIER, barrier, barrier - returned, r->attempts,
           r->completed)) return -5;
    res->kicks = r->kicks; res->attempts = r->attempts;
    res->completed = r->completed;
    return 0;
}

int lk_wdt_service_run(const struct lk_wdt_service_io *io,
                       const struct lk_wdt_service_cfg *cfg,
                       struct lk_wdt_service_result *res)
{
    if (!io || !io->read32 || !io->write32 || !io->ticks || !io->emit ||
        !cfg || !res || cfg->base != LK_WDT_RENEW_BASE ||
        (cfg->base & 3) || !cfg->frequency || cfg->frequency > 1000000000ull ||
        !cfg->budget_s || !cfg->interval_s || !cfg->heartbeat_s ||
        !cfg->max_kicks || !cfg->max_polls || !cfg->max_equal)
        return -1;
    *res = (struct lk_wdt_service_result){0};
    const lk_u64 limit = ~(lk_u64)0;
    if (cfg->frequency > limit / cfg->budget_s) return -2;
    lk_u64 window = cfg->budget_s * cfg->frequency;
    if (cfg->start > limit - window) return -2;
    lk_u64 deadline = cfg->start + window;
    if (deadline > limit - cfg->frequency) return -2;
    if (cfg->frequency > limit / cfg->heartbeat_s) return -2;
    lk_u64 hb = cfg->heartbeat_s * cfg->frequency;
    if (cfg->frequency > limit / cfg->interval_s) return -2;
    lk_u64 interval = cfg->interval_s * cfg->frequency;
    if (cfg->start > limit - hb || cfg->start > limit - interval) return -2;

    struct lk_wdt_renew engine;
    g_adapter.io = io;
    struct lk_wdt_renew_io wio = {.context = &g_adapter,
        .read32 = lk_wdt_service_read_adapter, .write32 = lk_wdt_service_write_adapter};
    if (lk_wdt_renew_init(&engine, &wio, cfg->base, cfg->frequency, cfg->start,
                          cfg->interval_s, cfg->max_kicks, cfg->budget_s))
        return -3;
    if (lk_wdt_renew_arm(&engine, cfg->start)) return -3;
    engine.next_kick = cfg->start;
    res->start = cfg->start; res->deadline = deadline; res->last = cfg->start;
    if (se(io, SVC_ARM, cfg->base + LK_WDT_RENEW_RST, LK_WDT_RENEW_RST_RELOAD,
           cfg->budget_s, cfg->max_kicks))
        return -5;

    lk_u64 next_hb = cfg->start + hb;
    lk_u32 equal_run = 0;
    for (;;) {
        lk_u64 c = io->ticks(io->ctx);
        if (c < res->last) { (void)se(io, SVC_REFUSED, 7, c, res->last, deadline); return -7; }
        if (c > deadline + cfg->frequency) { (void)se(io, SVC_REFUSED, 8, c, res->last, deadline); return -8; }
        if (c == res->last) {
            ++equal_run; ++res->equal; ++res->polls;
            if (equal_run >= cfg->max_equal) {
                (void)se(io, SVC_REFUSED, 11, c, res->polls, equal_run);
                return -11;
            }
            if (res->polls >= cfg->max_polls) {
                (void)se(io, SVC_REFUSED, 10, c, res->polls, deadline);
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
        equal_run = 0;
        res->last = c;
        if (c >= deadline) {
            if (se(io, SVC_END, c - cfg->start, res->polls, res->equal,
                   engine.kicks)) return -5;
            res->status = 1;
            return 1;
        }
        if (c >= next_hb) {
            if (se(io, SVC_HEARTBEAT, c, res->polls, res->equal, engine.kicks))
                return -5;
            if (se(io, SVC_STATS, deadline - c, engine.attempts,
                   engine.completed, engine.kicks)) return -5;
            next_hb += hb;
            while (next_hb <= c) next_hb += hb;
        }
        if (engine.kicks < cfg->max_kicks && c >= engine.next_kick) {
            int rc = service_kick(io, cfg, &engine, c, res);
            if (rc) return rc;
            /* no catch-up: skip all missed slots, never emit multiple kicks. */
            while (engine.next_kick <= c) engine.next_kick += interval;
        }
        res->polls++;
        if (res->polls >= cfg->max_polls) return -10;
#ifdef __aarch64__
        __asm__ volatile("yield");
#else
        __asm__ volatile("" ::: "memory");
#endif
    }
}

/* callbacks receive the service io through a small wrapper stored as context */
int lk_wdt_service_read_adapter(void *ctx, lk_u64 address, lk_u32 *value)
{
    struct adapter_ctx *a = ctx;
    return a->io->read32(a->io->ctx, address, value);
}
int lk_wdt_service_write_adapter(void *ctx, lk_u64 address, lk_u32 value)
{
    struct adapter_ctx *a = ctx;
    return a->io->write32(a->io->ctx, address, value);
}

#ifndef LK_WDT_SERVICE_HOST_TEST
#include <lk/fdt.h>
#include <lk/pmsg_diag.h>
#include <lk/terminal.h>
#include <lk/cpu.h>
#include <lk/memory_map.h>

struct svc_hw { lk_u64 base; };
static int svc_rd(void *ctx, lk_u64 addr, lk_u32 *v)
{
    struct svc_hw *h = ctx; (void)h;
#ifdef LK_CHOPIN_QEMU_WDT_SERVICE_SIM
    (void)addr; *v = ((addr & 0x0c) == 0x04) ? 0xF000u :
                     (((addr & 0x0c) == 0x0c) ? 0u : 0x7Du); return 0;
#else
    *v = *(volatile lk_u32 *)(lk_uptr)addr; return 0;
#endif
}
static int svc_wr(void *ctx, lk_u64 addr, lk_u32 v)
{
    (void)ctx;
#ifdef LK_CHOPIN_QEMU_WDT_SERVICE_SIM
#ifdef LK_CHOPIN_QEMU_WDT_SERVICE_ABORT_AT
    static unsigned qemu_writes;
    ++qemu_writes;
    if (qemu_writes == LK_CHOPIN_QEMU_WDT_SERVICE_ABORT_AT) {
        *(volatile lk_u32 *)(lk_uptr)0x100000000ull = 0xdead; /* real data abort */
    }
#endif
    (void)addr; (void)v; return 0;
#else
    *(volatile lk_u32 *)(lk_uptr)addr = v; return 0;
#endif
}
static lk_u64 svc_ticks(void *ctx) { (void)ctx; return lk_cpu_ticks(); }
static int svc_emit(void *ctx, unsigned char stage, lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d)
{
    (void)ctx; lk_u64 p[4] = {a, b, c, d};
    return lk_pmsg_diag_emit_verified(stage, lk_cpu_ticks(), p, 32);
}
int lk_platform_wdt_service_run(const struct lk_fdt *tree)
{
    struct lk_memory_range r[1] = {{0,0}}; lk_u32 n = 0;
    if (lk_fdt_root_resources(tree, "mediatek,toprgu", 0x10007000ull, r, 1, &n) ||
        n != 1 || r[0].base != 0x10007000ull || r[0].size < 0x10) {
        (void)svc_emit((void*)0, SVC_REFUSED, 1, 0, 0, 0);
        lk_terminal_wdt_service_refused();
    }
    struct svc_hw h = {.base = r[0].base};
    struct lk_wdt_service_io io = {.ctx=&h,.read32=svc_rd,.write32=svc_wr,
                                   .ticks=svc_ticks,.emit=svc_emit};
    struct lk_wdt_service_cfg c = {.base=r[0].base,
        .frequency=lk_cpu_counter_frequency(),.start=lk_cpu_ticks(),
        .budget_s=90,.interval_s=10,.heartbeat_s=5,.max_kicks=9,
        .max_polls=2000000000ull,.max_equal=1000000ull};
    const unsigned char *ba=0; lk_u32 bl=0; lk_u64 found=0, reason=0;
    if (!lk_fdt_chosen_property(tree, "bootargs", &ba, &bl) && ba) {
        static const char key[]="androidboot.bootreason=";
        for (lk_u32 i=0;i+sizeof(key)-1<=bl;++i){
            lk_u32 j=0; while(j+1<sizeof(key)&&ba[i+j]==(unsigned char)key[j])++j;
            if(j+1==sizeof(key)){found=1;for(lk_u32 k=0;k<8&&ba[i+sizeof(key)-1+k]&&ba[i+sizeof(key)-1+k]!=' ';++k)reason|=(lk_u64)ba[i+sizeof(key)-1+k]<<(8*k);break;}
        }
    }
    (void)svc_emit((void*)0, SVC_BOOTREASON, ba?1:0, bl, found, reason);
    struct lk_wdt_service_result res;
    int rc = lk_wdt_service_run(&io, &c, &res);
    if (rc == 1) lk_terminal_wdt_service_end();
    lk_terminal_wdt_service_refused();
    return 0;
}
#endif
