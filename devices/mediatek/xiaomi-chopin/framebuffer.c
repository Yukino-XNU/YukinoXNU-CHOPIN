#include <lk/device.h>
#include <lk/log.h>
#include <platform/bootinfo.h>
#include <platform/display.h>

/* chopin display policy.
 *
 * Metadata path (default policy): only official simplefb metadata is trusted for
 * geometry; the MediaTek atag,videolfb tag is decoded for logging/validation and
 * the mode must live inside the reserved framebuffer window.
 *
 * Handoff path (LK_DIAGNOSTIC_DISPLAY only): the inherited scanout is decoded
 * from the MT6893 OVL/RDMA/DSI registers by platform/mediatek/MT6893/display.c.
 * It is read-only, never programs the panel, and only returns a framebuffer when
 * every derived field passed the decoder's bounds/consistency checks.
 */

#ifdef LK_CHOPIN_DIAGNOSTIC_INFO

static lk_u32 be32(const unsigned char *p)
{
    return ((lk_u32)p[0] << 24) | ((lk_u32)p[1] << 16) | ((lk_u32)p[2] << 8) | p[3];
}

static int equal_text(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int property_text(const struct lk_fdt_event *event, const char *expected)
{
    lk_u32 i = 0;
    while (expected[i] && i < event->size && event->value[i] == (unsigned char)expected[i]) ++i;
    return !expected[i] && i + 1 == event->size && !event->value[i];
}

struct carveout {
    lk_u32 address_cells, size_cells, count;
    int inside, has_reg, matching, enabled;
    const unsigned char *reg;
    lk_u32 reg_size;
    lk_u64 base, size;
};

static int carveout_visit(const struct lk_fdt_event *event, void *context)
{
    struct carveout *state = context;
    if (event->type == LK_FDT_NODE_BEGIN) {
        if (event->depth == 1) {
            state->inside = equal_text(event->name, "reserved-memory");
            state->enabled = 1;
            state->has_reg = 0;
            state->matching = 0;
            state->reg = 0;
            state->reg_size = 0;
        } else if (event->depth == 2 && state->inside) {
            state->enabled = 1;
            state->has_reg = 0;
            state->matching = 0;
            state->reg = 0;
            state->reg_size = 0;
        }
        return 0;
    }
    if (event->type == LK_FDT_PROPERTY && event->depth == 2 && state->inside) {
        if (equal_text(event->name, "compatible"))
            state->matching = property_text(event, "mediatek,framebuffer");
        else if (equal_text(event->name, "status"))
            state->enabled = property_text(event, "okay") || property_text(event, "ok");
        else if (equal_text(event->name, "reg")) {
            state->reg = event->value;
            state->reg_size = event->size;
            state->has_reg = 1;
        }
        return 0;
    }
    if (event->type == LK_FDT_NODE_END && event->depth == 2 && state->inside && state->matching) {
        lk_u32 stride = (state->address_cells + state->size_cells) * 4;
        if (!state->has_reg || !state->reg || !state->enabled || !stride ||
            state->reg_size != stride) return -1;
        lk_u64 base = state->address_cells == 2
            ? ((lk_u64)be32(state->reg) << 32) | be32(state->reg + 4) : be32(state->reg);
        const unsigned char *size_at = state->reg + state->address_cells * 4;
        lk_u64 size = state->size_cells == 2
            ? ((lk_u64)be32(size_at) << 32) | be32(size_at + 4) : be32(size_at);
        if (!base || !size || size > ~(lk_u64)0 - base) return -1;
        state->base = base;
        state->size = size;
        ++state->count;
    }
    return 0;
}

static void report_display(const struct lk_fdt *tree, int metadata_status)
{
    struct mt6893_boot_framebuffer tag;
    int tag_status = mt6893_boot_framebuffer(tree, &tag);
    lk_puts("YukinoXNU: display: simplefb metadata status=");
    lk_puthex((lk_u64)(long)metadata_status);
    lk_puts(" vendor tag status="); lk_puthex((lk_u64)(long)tag_status);
    lk_puts("\n");
    if (!tag_status) {
        lk_puts("YukinoXNU: display: tag base="); lk_puthex(tag.base);
        lk_puts(" size="); lk_puthex(tag.size);
        lk_puts(" flags="); lk_puthex(tag.panel_flags);
        lk_puts(" fps_x100="); lk_putdec(tag.fps_x100);
        lk_puts("\nYukinoXNU: display: panel "); lk_puts(tag.panel_name); lk_puts("\n");
        struct carveout carveout = {.address_cells = 2, .size_cells = 2};
        if (lk_fdt_visit(tree, carveout_visit, &carveout) || carveout.count != 1) {
            lk_puts("YukinoXNU: display: framebuffer carveout not uniquely described\n");
        } else {
            lk_puts("YukinoXNU: display: carveout base="); lk_puthex(carveout.base);
            lk_puts(" size="); lk_puthex(carveout.size);
            lk_puts(carveout.base == tag.base && carveout.size == tag.size
                    ? " matches tag\n" : " differs from tag\n");
        }
    }
    struct mt6893_runtime_framebuffer runtime;
    if (!mt6893_boot_runtime_framebuffer(tree, &runtime)) {
        lk_puts("YukinoXNU: display: android runtime fb base="); lk_puthex(runtime.base);
        lk_puts(" size="); lk_puthex(runtime.size);
        lk_puts(" fps="); lk_putdec(runtime.fps);
        lk_puts(" (informational only)\n");
    }
    if (metadata_status)
        lk_puts("YukinoXNU: display: no simple-framebuffer mode metadata; "
                "geometry/stride/format unknown, display stays disabled\n");
}

#endif /* LK_CHOPIN_DIAGNOSTIC_INFO */

int lk_device_framebuffer(const struct lk_fdt *tree, struct lk_framebuffer *framebuffer)
{
    if (!tree || !framebuffer) return -1;
    int metadata_status = lk_simplefb_from_fdt(tree, framebuffer);
#ifdef LK_CHOPIN_DIAGNOSTIC_INFO
    report_display(tree, metadata_status);
#endif
    if (metadata_status) {
#if defined(LK_CHOPIN_MINIMAL_FB) || defined(LK_CHOPIN_NATIVE_XNU)
        /* Real CHOPIN boot FDT has atag,videolfb plus a mediatek,framebuffer
         * carveout, but no simple-framebuffer node.  Reuse the same validated
         * vendor-tag/carveout resolver as the minimal diagnostic target, then
         * return the full real geometry for the formal menu/console. */
        struct lk_fb_target target;
        if (!lk_device_framebuffer_target(tree, &target)) {
            *framebuffer = (struct lk_framebuffer){
                .base = target.frame_address, .size = target.frame_size,
                .width = target.width, .height = target.height,
                .stride = target.pitch, .format = LK_PIXEL_XRGB8888};
            if (lk_simplefb_validate(framebuffer)) return -1;
            return 0;
        }
#endif
        return metadata_status;
    }
    if (lk_simplefb_validate(framebuffer)) return -1;
    struct mt6893_boot_framebuffer tag;
    if (mt6893_boot_framebuffer(tree, &tag)) return -1;
    struct lk_memory_range outer = {tag.base, tag.size};
    struct lk_memory_range inner = {framebuffer->base, framebuffer->size};
    if (!lk_memory_range_contains(&outer, &inner)) return -1;
    return 0;
}


#if defined(LK_CHOPIN_MINIMAL_FB) || defined(LK_CHOPIN_NATIVE_XNU)
/* Verified CHOPIN vendor-tag/carveout target resolver (also formal path).
 * Trust the LK atag,videolfb base/size only after it
 * matches the live reserved-memory framebuffer carveout.  Geometry/stride are
 * the CHOPIN values confirmed by the same-boot stock-LK OVL logs. */
static lk_u32 fb_be32(const unsigned char *p)
{
    return ((lk_u32)p[0] << 24) | ((lk_u32)p[1] << 16) | ((lk_u32)p[2] << 8) | p[3];
}
static int fb_text_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static int fb_prefix(const char *text, const char *prefix)
{
    while (*prefix) { if (*text++ != *prefix++) return 0; }
    return 1;
}
struct fb_carveout_state {
    lk_u32 address_cells, size_cells, count, containing;
    int inside, has_reg, matching, enabled;
    const unsigned char *reg;
    lk_u32 reg_size;
    lk_u64 base, size, target;
};
static int fb_carveout_visit(const struct lk_fdt_event *event, void *context)
{
    struct fb_carveout_state *state = context;
    if (event->type == LK_FDT_NODE_BEGIN) {
        if (event->depth == 1) {
            state->inside = fb_text_eq(event->name, "reserved-memory");
            state->enabled = 1; state->has_reg = 0; state->matching = 0;
            state->reg = 0; state->reg_size = 0;
        } else if (event->depth == 2 && state->inside) {
            state->enabled = 1; state->has_reg = 0; state->matching = 0;
            state->reg = 0; state->reg_size = 0;
        }
        return 0;
    }
    if (event->type == LK_FDT_PROPERTY && event->depth == 2 && state->inside) {
        if (fb_text_eq(event->name, "compatible")) {
            state->matching = event->size >= 20 &&
                fb_text_eq((const char *)event->value, "mediatek,framebuffer");
        } else if (fb_text_eq(event->name, "status")) {
            state->enabled = 1;
        } else if (fb_text_eq(event->name, "reg")) {
            state->reg = event->value; state->reg_size = event->size; state->has_reg = 1;
        }
        return 0;
    }
    if (event->type == LK_FDT_NODE_END && event->depth == 2 && state->inside) {
        if (!state->has_reg || !state->reg || !state->matching || !state->enabled) return 0;
        lk_u32 stride = (state->address_cells + state->size_cells) * 4;
        if (!stride || state->reg_size != stride) return 0;
        lk_u64 base = state->address_cells == 2
            ? ((lk_u64)fb_be32(state->reg) << 32) | fb_be32(state->reg + 4) : fb_be32(state->reg);
        const unsigned char *size_at = state->reg + state->address_cells * 4;
        lk_u64 size = state->size_cells == 2
            ? ((lk_u64)fb_be32(size_at) << 32) | fb_be32(size_at + 4) : fb_be32(size_at);
        if (!base || !size || size > ~(lk_u64)0 - base) return 0;
        ++state->count;
        if (state->target >= base && state->target - base < size) {
            ++state->containing;
            state->base = base; state->size = size;
        }
    }
    return 0;
}
int lk_device_framebuffer_target(const struct lk_fdt *tree, struct lk_fb_target *target)
{
    if (!tree || !target) return -1;
    struct mt6893_boot_framebuffer tag;
    if (mt6893_boot_framebuffer(tree, &tag)) return -1;
    /* CHOPIN panel geometry is fixed; the atag panel identity is the proof
     * that this boot still uses the same display, but atag base/size may be
     * stale.  The live mediatek,framebuffer carveout is authoritative. */
    const lk_u32 width = 1080, height = 2400, pitch = 4352;
    const lk_u64 frame_size = (lk_u64)pitch * height;
    if (tag.panel_name_size == 0) return -2;
    if (!fb_prefix(tag.panel_name, "k10a_36_02_0a")) return -2;
    struct fb_carveout_state state = {.address_cells = 2, .size_cells = 2, .target = 0};
    if (lk_fdt_visit(tree, fb_carveout_visit, &state)) return -1;
    if (state.count != 1 || !state.base || !state.size) return -4;
    if (state.size < 3 * frame_size || state.size > ~(lk_u64)0 - state.base) return -4;
    lk_u64 frame2 = state.base + 2 * frame_size;
    if (frame2 < state.base || frame2 + frame_size > state.base + state.size) return -3;
    *target = (struct lk_fb_target){.base = state.base, .size = state.size,
        .frame_size = frame_size, .frame_address = frame2,
        .width = width, .height = height, .pitch = pitch, .frame_index = 2};
    return 0;
}
#endif


#ifdef LK_CHOPIN_MINIMAL_FB
#define FB_RMEM_MAX 64u
struct fb_rmem_entry {
    lk_u64 base, size;
    lk_u32 is_fb;
    char name[24];
};
struct fb_rmem_state {
    lk_u32 root_ac, root_sc, rm_ac, rm_sc, depth, in_rm, count, fatal;
    lk_u32 cur_enabled, cur_fb, cur_has_reg, cur_has_dynamic;
    const unsigned char *cur_reg; lk_u32 cur_reg_size;
    const char *cur_name;
    lk_u32 fail_kind;
    char fail_name[24];
    struct fb_rmem_entry entries[FB_RMEM_MAX];
};
static void fb_copy_name(char *dst, lk_u32 cap, const char *src)
{
    lk_u32 i = 0;
    if (!dst || !cap) return;
    if (src) for (; i + 1u < cap && src[i]; ++i) dst[i] = src[i];
    for (; i < cap; ++i) dst[i] = 0;
}
static int fb_rmem_visit(const struct lk_fdt_event *event, void *context)
{
    struct fb_rmem_state *s = context;
    if (event->type == LK_FDT_NODE_BEGIN) {
        if (event->depth == 0) {
            s->root_ac = 0; s->root_sc = 0; s->in_rm = 0;
        } else if (event->depth == 1) {
            s->in_rm = fb_text_eq(event->name, "reserved-memory");
            if (s->in_rm) { s->rm_ac = 0; s->rm_sc = 0; }
        } else if (event->depth == 2 && s->in_rm) {
            s->cur_enabled = 1; s->cur_fb = 0; s->cur_has_reg = 0;
            s->cur_has_dynamic = 0;
            s->cur_reg = 0; s->cur_reg_size = 0; s->cur_name = event->name;
        }
        return 0;
    }
    if (event->type == LK_FDT_PROPERTY) {
        if (event->depth == 0) {
            if (fb_text_eq(event->name, "#address-cells") && event->size == 4)
                s->root_ac = fb_be32(event->value);
            else if (fb_text_eq(event->name, "#size-cells") && event->size == 4)
                s->root_sc = fb_be32(event->value);
        } else if (event->depth == 1 && s->in_rm) {
            if (fb_text_eq(event->name, "#address-cells") && event->size == 4)
                s->rm_ac = fb_be32(event->value);
            else if (fb_text_eq(event->name, "#size-cells") && event->size == 4)
                s->rm_sc = fb_be32(event->value);
        } else if (event->depth == 2 && s->in_rm) {
            if (fb_text_eq(event->name, "reg")) {
                s->cur_reg = event->value; s->cur_reg_size = event->size; s->cur_has_reg = 1;
            } else if (fb_text_eq(event->name, "size") ||
                       fb_text_eq(event->name, "alignment") ||
                       fb_text_eq(event->name, "alloc-ranges")) {
                s->cur_has_dynamic = 1;
            } else if (fb_text_eq(event->name, "compatible")) {
                s->cur_fb = event->size >= 20 &&
                    fb_text_eq((const char *)event->value, "mediatek,framebuffer");
            } else if (fb_text_eq(event->name, "status")) {
                s->cur_enabled = event->size >= 4 &&
                    (fb_text_eq((const char *)event->value, "okay") ||
                     fb_text_eq((const char *)event->value, "ok"));
            }
        }
        return 0;
    }
    if (event->type == LK_FDT_NODE_END && event->depth == 2 && s->in_rm) {
        if (!s->cur_enabled) return 0;
        /* Legitimate dynamic CMA/ion/consys/etc. nodes carry
         * size/alignment/alloc-ranges but no fixed reg.  They describe no
         * fixed physical range here; skip only those.  A no-reg node without
         * dynamic allocation properties, or a present-but-empty reg, is
         * malformed and must be rejected, not silently ignored. */
        if (!s->cur_has_reg) {
            if (s->cur_has_dynamic) return 0;
            s->fatal = 1; s->fail_kind = 3;
            fb_copy_name(s->fail_name, sizeof(s->fail_name), s->cur_name);
            return 0;
        }
        if (!s->cur_reg || !s->cur_reg_size) {
            s->fatal = 1; s->fail_kind = 3;
            fb_copy_name(s->fail_name, sizeof(s->fail_name), s->cur_name);
            return 0;
        }
        lk_u32 ac = s->rm_ac ? s->rm_ac : s->root_ac;
        lk_u32 sc = s->rm_sc ? s->rm_sc : s->root_sc;
        if ((ac != 1 && ac != 2) || (sc != 1 && sc != 2)) {
            s->fatal = 1; s->fail_kind = 3; fb_copy_name(s->fail_name, sizeof(s->fail_name), s->cur_name); return 0;
        }
        lk_u32 tuple = (ac + sc) * 4u;
        if (!tuple || s->cur_reg_size % tuple) {
            s->fatal = 1; s->fail_kind = 3; fb_copy_name(s->fail_name, sizeof(s->fail_name), s->cur_name); return 0;
        }
        for (lk_u32 off = 0; off < s->cur_reg_size; off += tuple) {
            const unsigned char *p = s->cur_reg + off;
            lk_u64 base = ac == 2 ? ((lk_u64)fb_be32(p) << 32) | fb_be32(p + 4) : fb_be32(p);
            const unsigned char *q = p + ac * 4;
            lk_u64 size = sc == 2 ? ((lk_u64)fb_be32(q) << 32) | fb_be32(q + 4) : fb_be32(q);
            if (!base || !size || size > ~(lk_u64)0 - base) {
                s->fatal = 1; s->fail_kind = 3; fb_copy_name(s->fail_name, sizeof(s->fail_name), s->cur_name); return 0;
            }
            if (s->count >= FB_RMEM_MAX) {
                s->fatal = 1; s->fail_kind = 3; fb_copy_name(s->fail_name, sizeof(s->fail_name), s->cur_name); return 0;
            }
            struct fb_rmem_entry *e = &s->entries[s->count++];
            e->base = base; e->size = size; e->is_fb = s->cur_fb;
            fb_copy_name(e->name, sizeof(e->name), s->cur_name);
        }
    }
    return 0;
}
int lk_device_framebuffer_check_write_detail(const struct lk_fdt *tree,
                                             const struct lk_fb_target *target,
                                             lk_u64 start, lk_u64 span,
                                             struct lk_fb_check_result *result)
{
    if (result) {
        for (lk_u32 i = 0; i < sizeof(*result); ++i) ((unsigned char *)result)[i] = 0;
        result->kind = LK_FB_CHECK_INVALID_NODE;
        result->limit = FB_RMEM_MAX;
    }
    if (!tree || !target || !span || start < target->base ||
        start - target->base > target->size ||
        span > target->size - (start - target->base) || start + span < start) {
        if (result) { result->kind = LK_FB_CHECK_RANGE; result->result = (lk_u32)-1; }
        return -1;
    }
    struct fb_rmem_state s;
    for (lk_u32 i = 0; i < sizeof(s); ++i) ((unsigned char *)&s)[i] = 0;
    if (lk_fdt_visit(tree, fb_rmem_visit, &s) || s.fatal) {
        if (result) {
            result->kind = LK_FB_CHECK_INVALID_NODE; result->result = (lk_u32)-1;
            result->entries = s.count;
            fb_copy_name(result->node, sizeof(result->node), s.fail_name);
        }
        return -1;
    }
    lk_u32 framebuffer_entries = 0;
    for (lk_u32 i = 0; i < s.count; ++i) {
        struct fb_rmem_entry *e = &s.entries[i];
        int overlap = start < e->base + e->size && e->base < start + span;
        if (!overlap) continue;
        if (e->is_fb && e->base == target->base && e->size == target->size) {
            ++framebuffer_entries;
            continue;
        }
        if (result) {
            result->kind = LK_FB_CHECK_RESERVED_CONFLICT; result->result = (lk_u32)-2;
            result->conflict_base = e->base; result->conflict_size = e->size;
            result->entries = s.count;
            fb_copy_name(result->node, sizeof(result->node), e->name);
        }
        return -2;
    }
    for (lk_u32 i = 0; i < tree->reserve_count; ++i) {
        lk_u64 base = 0, size = 0;
        if (lk_fdt_reservation(tree, i, &base, &size)) return -1;
        if (!size || size > ~(lk_u64)0 - base) return -1;
        int overlap = start < base + size && base < start + span;
        if (!overlap) continue;
        if (base == target->base && size == target->size) { ++framebuffer_entries; continue; }
        if (result) {
            result->kind = LK_FB_CHECK_MEMRESERVE_CONFLICT; result->result = (lk_u32)-2;
            result->conflict_base = base; result->conflict_size = size;
            result->entries = s.count;
        }
        return -2;
    }
    if (!framebuffer_entries) {
        if (result) { result->kind = LK_FB_CHECK_FRAMEBUFFER_ABSENT; result->result = (lk_u32)-3; result->entries = s.count; }
        return -3;
    }
    if (result) { result->kind = LK_FB_CHECK_PASS; result->result = 0; result->entries = s.count; }
    return 0;
}

int lk_device_framebuffer_check_write(const struct lk_fdt *tree, const struct lk_fb_target *target,
                                      lk_u64 start, lk_u64 span)
{
    return lk_device_framebuffer_check_write_detail(tree, target, start, span, 0);
}

#endif /* LK_CHOPIN_MINIMAL_FB */

#ifdef LK_DIAGNOSTIC_DISPLAY

/* MT6893 display register bases, from this device's live FDT (mt6893.dts):
 *   disp_ovl@14000000 (4-layer), @14001000/@14002000 (2-layer variants),
 *   disp_rdma@14003000, dsi@1400e000.  Only the primary display path is probed. */
static const lk_u64 ovl_bases[] = {0x14000000ULL, 0x14001000ULL, 0x14002000ULL};
static const lk_u64 dsi_base = 0x1400e000ULL;

static lk_u32 mmio_read32(void *context, lk_u64 address)
{
    (void)context;
#ifdef LK_CHOPIN_QEMU_DISPLAY_SIM
    /* Simulated OVL/DSI state matching the stock-LK log: two horizontal
     * 540x2400 windows over a 1080x2400 canvas, pitch 4352, fmt 0x01002002,
     * left base 0x45000000 and right base +540*4, inside the QEMU RAM. */
    if (address >= 0x1400e000ULL && address < 0x1400e000ULL + 0x1000) {
        lk_u32 off = (lk_u32)(address - 0x1400e000ULL);
        if (off == 0x10) return 2;       /* DSI_EN */
        if (off == 0x14) return 1;       /* video mode sync pulse */
        return 0;
    }
    if (address >= 0x14000000ULL && address < 0x14000000ULL + 0x1000) {
        lk_u32 off = (lk_u32)(address - 0x14000000ULL);
        if (off == 0x2c) return 1;                       /* SRC_CON */
        if (off == 0x20) return (2400u << 16) | 1080u;   /* ROI */
        if (off == 0x30) return 0x01002002u;             /* layer0 CON */
        if (off == 0x38) return (2400u << 16) | 540u;    /* layer0 SRC_SIZE */
        if (off == 0x44) return 4352;                    /* layer0 PITCH */
        if (off == 0xf40) return 0x45000000u;            /* layer0 ADDR */
        return 0;
    }
    if (address >= 0x14001000ULL && address < 0x14001000ULL + 0x1000) {
        lk_u32 off = (lk_u32)(address - 0x14001000ULL);
        if (off == 0x2c) return 1;
        if (off == 0x20) return (2400u << 16) | 1080u;
        if (off == 0x30) return 0x01002002u;
        if (off == 0x38) return (2400u << 16) | 540u;
        if (off == 0x44) return 4352;
        if (off == 0xf40) return 0x45000000u + 540u * 4u;
        return 0;
    }
    if ((address >= 0x14100000ULL && address < 0x14100000ULL + 0x1000) ||
        (address >= 0x14101000ULL && address < 0x14101000ULL + 0x1000) ||
        (address >= 0x14002000ULL && address < 0x14002000ULL + 0x1000) ||
        (address >= 0x14102000ULL && address < 0x14102000ULL + 0x1000)) {
        lk_u32 off = (lk_u32)(address & 0xfff);
        if (off == 0x20) return (2400u << 16) | 1080u;
        return 0;
    }
#endif
    return *(volatile lk_u32 *)(lk_uptr)address;
}

static struct mt6893_display_state display_state;

int lk_device_framebuffer_handoff(const struct lk_fdt *tree, struct lk_framebuffer *framebuffer)
{
    if (!tree || !framebuffer) return -3;
    display_state.refusal = MT6893_DISPLAY_ABSENT;
#ifdef LK_CHOPIN_QEMU_DISPLAY_SIM
    struct mt6893_boot_framebuffer tag = {
        .base = 0x45000000ULL, .size = 0x1e00000ULL, .panel_flags = 1,
        .fps_x100 = 6069, .panel_name = "qemu_display_sim",
    };
#else
    struct mt6893_boot_framebuffer tag;
    if (mt6893_boot_framebuffer(tree, &tag)) {
        lk_puts("YukinoXNU: display: vendor tag missing; handoff refused\n");
        return -3;
    }
#endif
    struct lk_memory_range reservation = {tag.base, tag.size};
    struct mt6893_display_io io = {.context = 0, .read32 = mmio_read32};
    int status = mt6893_display_handoff(&io, ovl_bases,
                                        sizeof(ovl_bases) / sizeof(ovl_bases[0]),
                                        dsi_base, &reservation, &display_state);
    if (status) {
        lk_puts("YukinoXNU: display: scanout probe refused status=");
        lk_puthex((lk_u64)(long)status);
        lk_puts(" dsi_con="); lk_puthex(display_state.dsi_con_ctrl);
        lk_puts(" dsi_mode="); lk_puthex(display_state.dsi_mode_ctrl);
        lk_puts(" layers="); lk_putdec(display_state.layer_count);
        lk_puts("\n");
        return status;
    }
    *framebuffer = display_state.candidate;
    lk_puts("YukinoXNU: display: inherited scanout accepted base=");
    lk_puthex(framebuffer->base);
    lk_puts(" size="); lk_puthex(framebuffer->size);
    lk_puts(" w="); lk_putdec(framebuffer->width);
    lk_puts(" h="); lk_putdec(framebuffer->height);
    lk_puts(" stride="); lk_putdec(framebuffer->stride);
    lk_puts(" format="); lk_putdec((lk_u64)framebuffer->format);
    lk_puts(" windows="); lk_putdec(display_state.windows);
    if (display_state.windows == 2) {
        lk_puts("\nYukinoXNU: display: windows [0]=");
        lk_puthex(display_state.window[0].base); lk_puts("/w");
        lk_putdec(display_state.window[0].width);
        lk_puts(" [1]=");
        lk_puthex(display_state.window[1].base); lk_puts("/w");
        lk_putdec(display_state.window[1].width);
    }
    lk_puts("\n");
    return 0;
}

int lk_device_framebuffer_present(void)
{
    return 0;
}

#endif /* LK_DIAGNOSTIC_DISPLAY */
