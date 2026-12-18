#include <platform/xnu.h>
#include <lk/fdt.h>
#ifdef LK_XNU_BOOTSTRAP
__attribute__((weak)) int lk_device_xnu_touch(struct lk_adt_writer *w,const struct lk_xnu_environment *env)
{(void)w;(void)env;return 0;}
__attribute__((weak)) int lk_device_xnu_power(struct lk_adt_writer *w,const struct lk_xnu_environment *env)
{(void)w;(void)env;return 0;}
__attribute__((weak)) int lk_device_xnu_wifi(struct lk_adt_writer *w,const struct lk_xnu_environment *env)
{(void)w;(void)env;return 0;}
#include <lk/adt.h>
#include <lk/secure_rng.h>
#include <platform/display.h>
#include <platform/ufs.h>
#endif

int mt6985_xnu_resources(const struct lk_fdt *tree, struct lk_xnu_io *io)
{
    if (!io) return -1;
    *io = (struct lk_xnu_io){0};
    struct lk_memory_range reg[2]; lk_u32 count;
    if (!tree || lk_fdt_root_resources(tree, "arm,gic-v3", 0x0c400000, reg, 2, &count) ||
        count != 2 || reg[0].size != 0x40000 ||
        reg[1].base != 0x0c440000 || reg[1].size != 0x200000) return -1;
    /* Captured corot FDT identifies MT6985 GICD/GICR resources. This only
     * publishes the controller window; it neither probes nor reconfigures it.
     * No PL011 node: MT6985's UARTs are not compatible with that interface. */
    *io = (struct lk_xnu_io){.soc = {0x0c400000, 0x240000}, .gicd = reg[0], .gicr = reg[1]};
    return 0;
}

#ifdef LK_XNU_BOOTSTRAP
int mt6985_xnu_trace_io(const struct lk_fdt *tree, struct lk_memory_range *io)
{
    struct mt6985_display_resources resources;
    if (!io || mt6985_display_resources(tree, &resources)) return -1;
    *io = (struct lk_memory_range){0x14000000, 0x02000000};
    return 0;
}

int mt6985_xnu_describe(struct lk_adt_writer *w, const struct lk_xnu_environment *env)
{
    struct lk_secure_rng_config rng;
    struct mt6985_display_resources display;
    struct lk_memory_range ufs;
    if (!env || !env->random_seed || !env->framebuffer ||
        lk_simplefb_validate(env->framebuffer) ||
        lk_platform_secure_rng_config(env->tree, &rng) ||
        mt6985_display_resources(env->tree, &display) || mt6985_ufs_resources(env->tree,&ufs)) return -1;
    const struct lk_framebuffer *fb = env->framebuffer;
    if (lk_adt_begin(w, "yukino-entropy") ||
        lk_adt_string(w, "compatible", "mediatek,mt6985-sec-rng") ||
        lk_adt_property(w, "method-fid", &rng.fid, 4) ||
        lk_adt_property(w, "argument", &rng.argument, 4) || lk_adt_end(w) ||
        lk_adt_begin(w, "yukino-framebuffer") ||
        lk_adt_string(w, "compatible", "mediatek,mt6985-inherited-display") ||
        lk_adt_u64_pair(w, "reg", fb->base, fb->size) ||
        lk_adt_property(w, "width", &fb->width, 4) ||
        lk_adt_property(w, "height", &fb->height, 4) ||
        lk_adt_property(w, "stride", &fb->stride, 4) ||
        lk_adt_property(w, "format", &fb->format, 4)) return -1;
    const struct lk_memory_range banks[] = {display.ovl, display.dsi, display.mutex,
        display.ovl_mutex, display.side_mutex, display.side_ovl_mutex, display.side_ovl};
    unsigned char registers[7 * 16];
    for (unsigned i = 0; i < 7; ++i)
        for (unsigned j = 0; j < 8; ++j) {
            registers[i * 16 + j] = banks[i].base >> (j * 8);
            registers[i * 16 + 8 + j] = banks[i].size >> (j * 8);
        }
    lk_u32 read_only=env->root_partition ? 0:1;
    return lk_adt_property(w, "display-reg", registers, sizeof(registers)) || lk_adt_end(w) ||
        lk_adt_begin(w,"yukino-storage") || lk_adt_string(w,"compatible","mediatek,mt6985-ufshci") ||
        lk_adt_u64_pair(w,"reg",ufs.base,ufs.size) ||
        (env->root_partition && lk_adt_string(w,"root-partition",env->root_partition)) ||
        lk_adt_property(w,"read-only",&read_only,sizeof(read_only)) || lk_adt_end(w) ||
        lk_device_xnu_touch(w,env) || lk_device_xnu_power(w,env) || lk_device_xnu_wifi(w,env);
}
#endif
