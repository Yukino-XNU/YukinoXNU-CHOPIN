#include <platform/xnu_chopin.h>
#include <platform/gic_runtime.h>
#include <lk/memory.h>
#include <lk/simplefb.h>
#include <lk/adt.h>
#include <lk/device.h>
#include <lk/log.h>
#include <platform/mt6893_io.h>
#include <platform/watchdog.h>
#include <platform/ufs.h>

#define CHOPIN_XNU_PAGE 16384ull
#if __STDC_HOSTED__
#define YUK_WIFI_PAYLOAD_ATTR __attribute__((weak))
#else
#define YUK_WIFI_PAYLOAD_ATTR __attribute__((visibility("hidden")))
#endif
extern unsigned char __wifi_payload_start[] YUK_WIFI_PAYLOAD_ATTR;
extern unsigned char __wifi_payload_end[] YUK_WIFI_PAYLOAD_ATTR;
extern lk_u32 lk_platform_pmsg_session(void);

int lk_m23_xnu_validate_layout(const struct lk_m23_layout *l)
{
    if(!l||l->page_size!=CHOPIN_XNU_PAGE)return -1;
    if(!l->usable_base||!l->usable_size||(l->usable_base&(CHOPIN_XNU_PAGE-1)))return -2;
    if(!l->gicd||!l->gicr||!l->cpus||l->cpus>8)return -3;
    if(l->gicd!=CHOPIN_GICD_BASE||l->gicr!=CHOPIN_GICR_BASE)return -4;
    return 0;
}
int lk_m23_xnu_chopin_info(const struct lk_fdt *tree,struct lk_m23_layout *out)
{
    if(!tree||!out)return -1;
    *out=(struct lk_m23_layout){0};
    struct lk_gic_runtime g;
    if(lk_gic_runtime_parse(tree,&g))return -2;
    out->page_size=CHOPIN_XNU_PAGE;
    out->gicd=(lk_u64)g.distributor.base;
    out->gicr=(lk_u64)g.redistributors.base;
    out->cpus=g.cpus;
    /* Memory range is supplied by the existing verified memory map, not guessed. */
    struct lk_memory_range mem[8]; lk_u32 n=0;
    if(lk_fdt_root_resources(tree,"mediatek,memory",0x40000000ull,mem,8,&n)==0&&n)
    { out->usable_base=mem[0].base; out->usable_size=mem[0].size; }
    if(!out->usable_base){out->usable_base=0x40000000ull;out->usable_size=0;}
    return lk_m23_xnu_validate_layout(out);
}
static int m23_resources(const struct lk_fdt *tree,struct lk_xnu_io *io)
{
    if(!tree||!io)return -1;
#ifdef LK_CHOPIN_QEMU_AFFINITY
    /* QEMU virt GICv3 physical aperture; test-only, never device. */
    io->soc=(struct lk_memory_range){0x08000000ULL,0x02000000ULL};
    io->gicd=(struct lk_memory_range){0x08000000ULL,0x00010000ULL};
    io->gicr=(struct lk_memory_range){0x080a0000ULL,0x00100000ULL};
    io->pl011=(struct lk_memory_range){0x09000000ULL,0x00001000ULL};
    return 0;
#endif
    struct lk_gic_runtime g;
    if(lk_gic_runtime_parse(tree,&g))return -2;
    io->gicd=g.distributor;io->gicr=g.redistributors;
    io->soc=(struct lk_memory_range){g.distributor.base, (g.redistributors.base+g.redistributors.size)-g.distributor.base};
    return 0;
}
#ifdef LK_CHOPIN_QEMU_AFFINITY
/* QEMU-only trace I/O block (PL011 aperture). Never compiled for the device. */
static int m23_trace_io(const struct lk_fdt *tree, struct lk_memory_range *io)
{
    if (!tree || !io) return -1;
    struct lk_gic_runtime g;
    if (lk_gic_runtime_parse(tree, &g)) return -1;
    *io = (struct lk_memory_range){0x09000000ULL, 0x00001000ULL};
    return 0;
}
#endif
static int m23_describe(struct lk_adt_writer *w, const struct lk_xnu_environment *env)
{
    if (!w || !env || !env->tree) return -1;
    struct lk_memory_range r;
    lk_u32 n = 0;
    int have_trng = !lk_fdt_root_resources(env->tree, "mediatek,trng", MT6893_TRNG_BASE, &r, 1, &n) &&
                    n == 1 && r.base == MT6893_TRNG_BASE && r.size >= 0x1000;
    /* CHOPIN firmware entropy + inherited display, following the official
     * MT6985 handoff shape: XNU's native VC probes /yukino-framebuffer before
     * any risky early init, so the framebuffer ADT must exist on CHOPIN too.
     * QEMU fixture compatibility "yukino,ram-framebuffer" takes the RAM
     * canvas path; no panel MMIO or guessed CHOPIN display registers. */
    static const lk_u32 chopin_rng_fid = 0xC200026AU;
    static const lk_u32 chopin_rng_arg = 0x74726e67U;
    const struct lk_framebuffer *fb = env->framebuffer;
    if (have_trng && (lk_adt_begin(w, "yukino-entropy") ||
        lk_adt_string(w, "compatible", "mediatek,mt6893-sec-rng") ||
        lk_adt_property(w, "method-fid", &chopin_rng_fid, sizeof(chopin_rng_fid)) ||
        lk_adt_property(w, "argument", &chopin_rng_arg, sizeof(chopin_rng_arg)) ||
        lk_adt_end(w))) return -1;
    /* Framebuffer is optional until the real v12 Simplefb descriptor is
     * proven compatible with the inherited-console probe; never fail Prepare
     * because the optional display handoff is absent. */
    if (fb && !lk_simplefb_validate(fb)) {
        if (lk_adt_begin(w, "yukino-framebuffer") ||
            lk_adt_string(w, "compatible", "yukino,ram-framebuffer") ||
            lk_adt_u64_pair(w, "reg", fb->base, fb->size) ||
            lk_adt_property(w, "width", &fb->width, 4) ||
            lk_adt_property(w, "height", &fb->height, 4) ||
            lk_adt_property(w, "stride", &fb->stride, 4) ||
            lk_adt_property(w, "format", &fb->format, 4) ||
            lk_adt_end(w)) return -1;
    }
    struct lk_memory_range pmsg;
    int pmsg_status = lk_device_persistent_pmsg(env->tree, &pmsg);
    lk_puts("YukinoXNU: pmsg adt status="); lk_puthex((lk_u64)(long)pmsg_status);
    lk_puts(" base="); lk_puthex(pmsg.base); lk_puts(" size="); lk_puthex(pmsg.size); lk_puts("\n");
    if (pmsg_status == 0 && pmsg.base && pmsg.size > 12) {
        lk_u32 boot_id = lk_platform_pmsg_session();
        if (lk_adt_begin(w, "yukino-pmsg") ||
            lk_adt_string(w, "compatible", "yukino,pmsg-ring") ||
            lk_adt_u64_pair(w, "reg", pmsg.base, pmsg.size) ||
            lk_adt_property(w, "boot-id", &boot_id, sizeof(boot_id)) ||
            lk_adt_string(w, "build-id", LK_CHOPIN_BUILD_TAG) || lk_adt_end(w)) return -1;
    }
    struct lk_memory_range ufs = {0};
    int ufs_status = mt6893_ufs_resources(env->tree, &ufs);
    lk_puts("YukinoXNU: ufs adt status="); lk_puthex((lk_u64)(long)ufs_status);
    lk_puts(" base="); lk_puthex(ufs.base); lk_puts(" size="); lk_puthex(ufs.size); lk_puts("\n");
    if (ufs_status == 0) {
        lk_u32 read_only = env->root_partition ? 0 : 1;
        if (lk_adt_begin(w, "yukino-storage") ||
            lk_adt_string(w, "compatible", "mediatek,mt6893-ufshci") ||
            lk_adt_u64_pair(w, "reg", ufs.base, ufs.size) ||
            (env->root_partition && lk_adt_string(w, "root-partition", env->root_partition)) ||
            lk_adt_property(w, "read-only", &read_only, sizeof(read_only)) ||
            lk_adt_end(w)) return -1;
    }
    struct lk_memory_range emi[2];
    if (lk_chopin_emi_ranges(emi) == 0) {
        unsigned char emi_raw[32];
        for (unsigned k = 0; k < 2U; ++k) {
            lk_u64 vals[2] = {emi[k].base, emi[k].size};
            for (unsigned v = 0; v < 2U; ++v) {
                for (unsigned b = 0; b < 8U; ++b)
                    emi_raw[(k * 2U + v) * 8U + b] = (unsigned char)(vals[v] >> (b * 8U));
            }
        }
        lk_puts("YukinoXNU: connsys emi="); lk_puthex(emi[0].base); lk_puts("/"); lk_puthex(emi[0].size);
        lk_puts(" wifi emi="); lk_puthex(emi[1].base); lk_puts("/"); lk_puthex(emi[1].size); lk_puts("\n");
        lk_uptr fw_begin = (lk_uptr)__wifi_payload_start;
        lk_uptr fw_end = (lk_uptr)__wifi_payload_end;
        if (lk_adt_begin(w, "yukino-connsys") ||
            lk_adt_string(w, "compatible", "mediatek,mt6893-connsys-emi") ||
            lk_adt_property(w, "emi-reg", emi_raw, sizeof(emi_raw)) ||
            (fw_end > fw_begin && (fw_end - fw_begin) >= 128U &&
             lk_adt_u64_pair(w, "firmware", fw_begin, fw_end - fw_begin)) ||
            lk_adt_end(w)) return -1;
    }
    struct lk_memory_range scp = {0};
    if (lk_chopin_scp_range(&scp) == 0) {
        lk_puts("YukinoXNU: scp dram="); lk_puthex(scp.base); lk_puts("/"); lk_puthex(scp.size); lk_puts("\n");
        if (lk_adt_begin(w, "yukino-scp") ||
            lk_adt_string(w, "compatible", "mediatek,mt6893-scp") ||
            lk_adt_u64_pair(w, "reg", scp.base, scp.size) ||
            lk_adt_end(w)) return -1;
    }
    return 0;
}
int lk_m23_xnu_chopin_profile(struct lk_xnu_profile *p)
{
    if(!p)return -1;
    *p=(struct lk_xnu_profile){.model="YukinoXNU MT6893 (chopin)",
        .compatible="xiaomi,chopin",
        .unavailable=0, /* official prepare gates decide readiness */
        .resources=m23_resources,.single_cpu=0,.psci_method=1,
        .describe=m23_describe,
        .sparse_memory=0};
#ifdef LK_CHOPIN_QEMU_AFFINITY
    p->psci_method=2;
    p->single_cpu=0;
    p->trace_io=m23_trace_io;
#ifdef LK_CHOPIN_QEMU_SPARSE
    /* QEMU-only sparse-memory fixture: exercise the real sparse/fallback path. */
    p->sparse_memory=1;
    p->trace_io=0;
#endif
#else
    p->sparse_memory=1;
    p->single_cpu=0;
#endif
    return 0;
}

void lk_platform_xnu_profile(struct lk_xnu_profile *profile)
{
    (void)lk_m23_xnu_chopin_profile(profile);
}

static lk_u32 wdt_rd(void *ctx, lk_u64 address)
{ (void)ctx; return *(volatile lk_u32 *)(lk_uptr)address; }
static void wdt_wr(void *ctx, lk_u64 address, lk_u32 value)
{ (void)ctx; *(volatile lk_u32 *)(lk_uptr)address = value; }
int lk_platform_wdt_handoff(const struct lk_fdt *tree)
{
    if (!tree) return -1;
    struct lk_memory_range r;
    lk_u32 n = 0;
    if (lk_fdt_root_resources(tree, "mediatek,toprgu", MT6893_TOPRGU_BASE,
                              &r, 1, &n) || n != 1 || r.base != MT6893_TOPRGU_BASE ||
        r.size < 0x10) return -1;
    struct mt6893_io io = {.read32 = (lk_u32 (*)(void *, lk_u64))0,
                           .write32 = (void (*)(void *, lk_u64, lk_u32))0};
    /* diagnostics.c owns the verified register semantics; use its injected IO ABI. */
    struct mt6893_wdt_io { void *context; lk_u32 (*read32)(void *, lk_u64);
                           void (*write32)(void *, lk_u64, lk_u32); } hw =
        {.context = 0, .read32 = (lk_u32 (*)(void *, lk_u64))wdt_rd,
         .write32 = (void (*)(void *, lk_u64, lk_u32))wdt_wr};
    io.read32 = (lk_u32 (*)(void *, lk_u64))wdt_rd;
    io.write32 = (void (*)(void *, lk_u64, lk_u32))wdt_wr;
    lk_u32 before = 0;
    int status = mt6893_wdt_disable((const struct mt6893_io *)&io, r.base, &before);
    (void)hw;
    return status;
}
