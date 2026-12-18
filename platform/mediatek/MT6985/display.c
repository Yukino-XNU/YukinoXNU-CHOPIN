#include <platform/display.h>
#include <lk/memory.h>
#include <lk/log.h>

#ifdef LK_DISPLAY_TEST
/* Host fixtures model hardware status changes; never used in device builds. */
extern lk_u32 mt6985_display_test_read(volatile lk_u32 *base, lk_u32 offset);
extern void mt6985_display_test_write(volatile lk_u32 *base, lk_u32 offset, lk_u32 value);
static lk_u32 read_reg(volatile lk_u32 *base, lk_u32 offset) { return mt6985_display_test_read(base, offset); }
static void write_reg(volatile lk_u32 *base, lk_u32 offset, lk_u32 value) { mt6985_display_test_write(base, offset, value); }
#else
static lk_u32 read_reg(volatile lk_u32 *base, lk_u32 offset) { return base[offset / 4]; }
static void write_reg(volatile lk_u32 *base, lk_u32 offset, lk_u32 value) { base[offset / 4] = value; }
#endif
static void barrier(void)
{
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static int refuse(struct mt6985_display_scanout *s, enum mt6985_display_refusal reason)
{
    s->refusal = reason;
    return reason == MT6985_DISPLAY_BUSY ? -4 :
           reason == MT6985_DISPLAY_FRAME_UNCONFIRMED ? -5 : -3;
}

const char *mt6985_display_refusal_name(enum mt6985_display_refusal reason)
{
    static const char names[][64] = {
        "accepted", "OVL disabled", "unsupported physical layer mask", "extended layers enabled",
        "DSI command path unavailable", "DSI reset, dual link or video mode", "unsupported linear layout or alpha",
        "unsupported pixel format", "framebuffer outside reservation or invalid geometry",
        "ambiguous or unsupported mutex", "scanout changed before submission", "DSI busy timeout",
        "unsupported DSI start mode", "fresh DSI frame completion not observed",
    };
    return (lk_u32)reason < sizeof(names) / sizeof(names[0]) ? names[reason] : "unknown";
}

#ifdef LK_DEBUG
static void dump_registers(volatile lk_u32 *base, const lk_u32 *offsets, lk_u32 count)
{
    for (lk_u32 i = 0; i < count; ++i) (void)lk_debug_mmio32(base + offsets[i] / 4);
}

static void dump_bank(const char *name, volatile lk_u32 *base, const lk_u32 *offsets, lk_u32 count)
{
    lk_debug_event(name, (lk_uptr)base);
    dump_registers(base, offsets, count);
}

void mt6985_display_debug_dump(const struct mt6985_display_view *v)
{
    if (!v || !v->ovl || !v->dsi || !v->mutex || !v->ovl_mutex ||
        !v->side_mutex || !v->side_ovl_mutex) return;
    static const lk_u32 ovl[] = {
        0x0c,0x20,0x24,0x2c,0x2d0,0x324,
        0x30,0x38,0x3c,0x40,0x44,0x4c,0xc0,0xf40,0xf4c,
        0x50,0x58,0x5c,0x60,0x64,0x6c,0xe0,0xf60,0xf6c,
    };
    static const lk_u32 dsi[] = {0,0x0c,0x10,0x14,0x18,0x1c,0x38,0x60,0x6c,0x104,0x160,0xd00};
    dump_bank("display.OVL0_2L",v->ovl,ovl,sizeof(ovl)/sizeof(ovl[0]));
    dump_bank("display.DSI0",v->dsi,dsi,sizeof(dsi)/sizeof(dsi[0]));
    volatile lk_u32 *banks[] = {v->mutex,v->side_mutex,v->ovl_mutex,v->side_ovl_mutex};
    static const char names[][32] = {"display.mutex","display.side_mutex",
                                     "display.OVL_mutex","display.side_OVL_mutex"};
    for (lk_u32 bank = 0; bank < 4; ++bank) {
        lk_debug_event(names[bank], (lk_uptr)banks[bank]);
        for (lk_u32 id = 0; id < 10; ++id) {
            lk_u32 delta = id * 0x20;
            lk_u32 mod0 = lk_debug_mmio32(banks[bank] + (0x30+delta)/4);
            lk_u32 mod1 = lk_debug_mmio32(banks[bank] + (0x34+delta)/4);
            if (!id || mod0 || mod1) {
                lk_u32 offsets[] = {0x20+delta,0x2c+delta};
                dump_registers(banks[bank],offsets,2);
            }
        }
        const lk_u32 control[] = {8};
        dump_registers(banks[bank],control,1);
    }
}

void mt6985_display_debug_submission(const struct mt6985_display_scanout *s)
{
    if (!s || !s->valid || s->mutex_id >= 10) return;
    const struct mt6985_display_view *v = &s->view;
    static const lk_u32 dsi[] = {0,0x0c,0x10,0x160};
    lk_u32 ovl[] = {0x08,0x240,0x24c + s->layer * 4};
    lk_u32 delta = s->mutex_id * 0x20;
    lk_u32 mutex[] = {4,8,0x20+delta,0x2c+delta,0x30+delta,0x34+delta};
    lk_debug_event("display.present.irq_before", s->irq_before);
    lk_debug_event("display.present.irq_after", s->irq_after);
    dump_bank("display.after.DSI0",v->dsi,dsi,4);
    dump_bank("display.after.OVL0_2L",v->ovl,ovl,3);
    dump_bank("display.after.mutex",v->mutex,mutex,6);
    dump_bank("display.after.side_mutex",v->side_mutex,mutex,6);
    dump_bank("display.after.OVL_mutex",v->ovl_mutex,mutex,6);
    dump_bank("display.after.side_OVL_mutex",v->side_ovl_mutex,mutex,6);
}
#endif

static enum mt6985_display_refusal capture_plane(volatile lk_u32 *ovl,
        const struct lk_memory_range *reserved, lk_u32 *r,
        struct lk_framebuffer *framebuffer, lk_u32 *selected_layer)
{
    r[0] = read_reg(ovl,0x0c); r[1] = read_reg(ovl,0x2c);
    r[2] = read_reg(ovl,0x24); r[3] = read_reg(ovl,0x20); r[4] = read_reg(ovl,0x324);
    if (!(r[0] & 1)) return MT6985_DISPLAY_OVL_OFF;
    if (!(r[1] & 3) || (r[1] & 0x1fc)) return MT6985_DISPLAY_LAYERS;
    if (r[4] & 7) return MT6985_DISPLAY_EXT_LAYERS;
    /* Physical layer 1 is above layer 0. A full-ROI opaque render in the
     * highest enabled physical layer covers lower layers without disabling
     * them or changing their buffers. Extended layers remain unsupported.
     */
    *selected_layer = (r[1] & 2) ? 1 : 0;
    lk_u32 layer = *selected_layer, delta = 0x20 * layer;
    r[5] = read_reg(ovl, 0x30 + delta); r[6] = read_reg(ovl, 0x38 + delta);
    r[7] = read_reg(ovl, 0x3c + delta); r[8] = read_reg(ovl, 0x4c + delta);
    r[9] = read_reg(ovl, 0x44 + delta); r[10] = read_reg(ovl, 0x40 + delta);
    r[11] = read_reg(ovl, 0xf40 + delta); r[12] = read_reg(ovl, 0xf4c + delta);
    r[13] = read_reg(ovl, 0x2d0);
    r[24] = read_reg(ovl, 0xc0 + delta);
    /* Refuse compression, rotation, clipping, scaling, color-key, non-memory
     * layers and 10/16-bit extended formats; do not reinterpret them as linear.
     */
    if ((r[2] & (1U << (layer + 4))) || (r[5] & 0xfaf00e00U) || !(r[24] & 1) ||
        ((r[5] & 0x100) && (r[5] & 255) != 255) ||
        r[7] || r[8] || r[3] != r[6] || ((r[13] >> (layer * 4)) & 3)) return MT6985_DISPLAY_LAYOUT;
    lk_u32 format = (r[5] >> 12) & 15, swapped = (r[5] >> 24) & 1;
    struct lk_framebuffer fb = {
        .base = ((lk_u64)(r[12] & 15) << 32) | r[11],
        .width = r[6] & 0x1fff, .height = (r[6] >> 16) & 0x1fff,
        .stride = (r[9] & 0xffff) | ((r[10] & 15) << 16),
    };
    if (format == 2) fb.format = swapped ? LK_PIXEL_ABGR8888 : LK_PIXEL_ARGB8888;
    else if (format == 3) fb.format = swapped ? LK_PIXEL_BGRA8888 : LK_PIXEL_RGBA8888;
    else return MT6985_DISPLAY_FORMAT;
    fb.size = (lk_u64)fb.stride * fb.height;
    if (lk_simplefb_validate(&fb)) return MT6985_DISPLAY_BOUNDS;
    /* A source window may begin partway across the shared canvas. The DMA
     * reads width pixels per row, not the padding after its final row. Using
     * stride * height here incorrectly rejects the right-hand pipe when the
     * reservation is exactly the full canvas, as handed to XNU.
     */
    struct lk_memory_range pixels = {fb.base,
        (lk_u64)(fb.height - 1) * fb.stride + (lk_u64)fb.width * 4};
    if (!lk_memory_range_contains(reserved, &pixels)) return MT6985_DISPLAY_BOUNDS;
    *framebuffer = fb;
    return MT6985_DISPLAY_ACCEPTED;
}

int mt6985_display_capture(const struct mt6985_display_view *view,
                          const struct lk_memory_range *reserved,
                          struct mt6985_display_scanout *s)
{
    if (!s) return -1;
    if (!view || !reserved) { s->valid = 0; return -1; }
    struct mt6985_display_view v = *view;
    memset(s, 0, sizeof(*s));
    if (!v.ovl || !v.dsi || !v.mutex || !v.ovl_mutex || !v.side_mutex || !v.side_ovl_mutex ||
        (((lk_uptr)v.ovl | (lk_uptr)v.dsi | (lk_uptr)v.mutex | (lk_uptr)v.ovl_mutex |
          (lk_uptr)v.side_mutex | (lk_uptr)v.side_ovl_mutex) & 3) ||
        !reserved->base || !reserved->size || reserved->size > ~(lk_u64)0 - reserved->base) return -1;
    s->view = v;
    lk_u32 *r = s->raw;
    enum mt6985_display_refusal plane_status = capture_plane(v.ovl,reserved,r,&s->framebuffer,&s->layer);
    if (plane_status) return refuse(s,plane_status);
    r[14] = read_reg(v.dsi, 0x10); r[15] = read_reg(v.dsi, 0x14);
    r[16] = read_reg(v.dsi, 0x0c); r[17] = read_reg(v.dsi, 0x60);
    r[20] = read_reg(v.mutex, 0x30); r[21] = read_reg(v.ovl_mutex, 0x30);
    r[22] = read_reg(v.mutex, 0x2c); r[23] = read_reg(v.ovl_mutex, 0x2c);
    if ((r[14] & 0x15) || (r[15] & 3)) return refuse(s, MT6985_DISPLAY_DSI_MODE);
    if (!(r[14] & 2)) {
        /* The CRC-verified corot handoff leaves CON_CTRL bit 1 clear, and
         * a write of 2 reads back as 0. Original BL2_EXT +0x34bd4..0x34d60
         * triggers the command path without requiring or writing this bit.
         * Accept that state only with the known lane/PHY/packet footprint.
         */
        r[25] = read_reg(v.dsi, 0x18); r[26] = read_reg(v.dsi, 0x104);
        r[27] = read_reg(v.dsi, 0xd00);
        if ((r[25] & 0x3c) != 0x3c || (r[26] & 7) != 1 ||
            (r[17] & 0x780ff) != 0x8001 || r[27] != 0x002c3909)
            return refuse(s, MT6985_DISPLAY_DSI_OFF);
    }
    for (lk_u32 id = 0; id < 10; ++id) {
        lk_u32 offset = id * 0x20;
        if (!(read_reg(v.mutex, 0x30 + offset) & (1U << 20)) ||
            !(read_reg(v.ovl_mutex, 0x30 + offset) & 1)) continue;
        r[18] |= 1U << id;
        if ((read_reg(v.mutex, 0x2c + offset) & 7) ||
            (read_reg(v.ovl_mutex, 0x2c + offset) & 7)) { r[19] |= 1U << id; continue; }
        s->mutex_id = id;
    }
    if (!r[18] || (r[18] & (r[18] - 1)) || r[19]) return refuse(s, MT6985_DISPLAY_MUTEX);
    volatile lk_u32 *banks[] = {v.mutex,v.side_mutex,v.ovl_mutex,v.side_ovl_mutex};
    lk_u32 offset = s->mutex_id * 0x20;
    for (lk_u32 bank = 0; bank < 4; ++bank) {
        s->mutex_mod[bank][0] = read_reg(banks[bank],0x30 + offset);
        s->mutex_mod[bank][1] = read_reg(banks[bank],0x34 + offset);
        s->mutex_sof[bank] = read_reg(banks[bank],0x2c + offset);
        s->mutex_cfg[bank] = read_reg(banks[bank],8);
    }
    lk_u32 side_disp = s->mutex_mod[1][0] | s->mutex_mod[1][1];
    lk_u32 side_ovl = s->mutex_mod[3][0] | s->mutex_mod[3][1];
    if (!!side_disp != !!side_ovl) return refuse(s, MT6985_DISPLAY_MUTEX);
    s->side_active = !!side_disp;
    /* A companion pipe must already have a matching single-frame mutex.
     * Do not manufacture module masks or alter SOF/EOF routing.
     */
    for (lk_u32 bank = 0; bank < 4; ++bank) {
        if ((bank & 1) && !s->side_active) continue;
        if (s->mutex_sof[bank] & 0x1c7) return refuse(s, MT6985_DISPLAY_MUTEX);
    }
    s->reservation = *reserved; s->valid = 1;
    return 0;
}

static int capture_canvas(struct mt6985_display_scanout *s,
                          lk_u32 width, lk_u32 height, struct lk_framebuffer *canvas, int trace)
{
    if (!s || !s->valid || !canvas) return -1;
    s->canvas_valid = 0;
    if (s->framebuffer.width == width && s->framebuffer.height == height) {
        *canvas = s->framebuffer;
        return 0;
    }
    if (!s->side_active || !(s->mutex_mod[3][0] & 1) || !s->view.side_ovl) return -2;
    if ((lk_uptr)s->view.side_ovl & 3) return -1;
#ifdef LK_DEBUG
    static const lk_u32 offsets[] = {0x0c,0x20,0x24,0x2c,0x324,
        0x30,0x38,0x3c,0x40,0x44,0x4c,0xc0,0xf40,0xf4c,
        0x50,0x58,0x5c,0x60,0x64,0x6c,0xe0,0xf60,0xf6c,0x2d0};
    if (trace) dump_bank("display.companion.OVL",s->view.side_ovl,offsets,sizeof(offsets)/sizeof(offsets[0]));
#else
    (void)trace;
#endif
    lk_u32 raw[28] = {0}, layer;
    struct lk_framebuffer right, result;
    enum mt6985_display_refusal status = capture_plane(s->view.side_ovl,&s->reservation,raw,&right,&layer);
    if (trace) lk_debug_event("display.companion.refusal",status);
    if (status) return -3;
    if (s->framebuffer.height != height || right.height != height ||
        lk_simplefb_join_horizontal(&s->framebuffer,&right,width,&result)) return -3;
    s->companion = right; s->companion_layer = layer;
    s->canvas = result; s->canvas_valid = 1;
    *canvas = result;
    return 0;
}

int mt6985_display_canvas(struct mt6985_display_scanout *s,
                          lk_u32 width, lk_u32 height, struct lk_framebuffer *canvas)
{
    return capture_canvas(s,width,height,canvas,1);
}

static int wait_idle(volatile lk_u32 *dsi)
{
    for (lk_u32 i = 0; i < 20000000U; ++i) if (!(read_reg(dsi, 0x0c) & (1U << 31))) return 0;
    return -4;
}

static int validate_scanout(struct mt6985_display_scanout *s)
{
    if (!s || !s->valid || s->mutex_id >= 10) return -1;
    struct mt6985_display_scanout current;
    struct lk_memory_range range = s->reservation;
    if (mt6985_display_capture(&s->view, &range, &current) || current.mutex_id != s->mutex_id || current.layer != s->layer ||
        current.framebuffer.base != s->framebuffer.base || current.framebuffer.width != s->framebuffer.width ||
        current.framebuffer.height != s->framebuffer.height || current.framebuffer.stride != s->framebuffer.stride ||
        current.framebuffer.format != s->framebuffer.format) return refuse(s, MT6985_DISPLAY_CHANGED);
    if (current.side_active != s->side_active) return refuse(s, MT6985_DISPLAY_CHANGED);
    for (lk_u32 bank = 0; bank < 4; ++bank)
        if (current.mutex_mod[bank][0] != s->mutex_mod[bank][0] ||
            current.mutex_mod[bank][1] != s->mutex_mod[bank][1] ||
            current.mutex_sof[bank] != s->mutex_sof[bank] ||
            current.mutex_cfg[bank] != s->mutex_cfg[bank]) return refuse(s, MT6985_DISPLAY_CHANGED);
    if (s->canvas_valid) {
        struct lk_framebuffer canvas;
        if (capture_canvas(&current,s->canvas.width,s->canvas.height,&canvas,0) ||
            current.companion_layer != s->companion_layer ||
            current.companion.base != s->companion.base ||
            current.companion.width != s->companion.width ||
            current.companion.height != s->companion.height ||
            current.companion.stride != s->companion.stride ||
            current.companion.format != s->companion.format) return refuse(s,MT6985_DISPLAY_CHANGED);
    }
    return 0;
}

int mt6985_display_opaque(struct mt6985_display_scanout *s)
{
    int status = validate_scanout(s);
    if (status) return status;
    volatile lk_u32 *planes[] = {s->view.ovl, s->view.side_ovl};
    const lk_u32 layers[] = {s->layer, s->companion_layer};
    const lk_u32 count = s->canvas_valid ? 2U : 1U;
    lk_u32 control[2];
    for (lk_u32 i = 0; i < count; ++i)
        control[i] = read_reg(planes[i], 0x30 + layers[i] * 0x20);
    /* Native Boot_Video is BGRX: XNU leaves the high byte unused. The vendor
     * OVL driver clears AEN for opaque XRGB8888 too. Disable blending on the
     * adopted planes, preserving their pixel format, address and geometry. */
    for (lk_u32 i = 0; i < count; ++i)
        if (control[i] & 0x100)
            write_reg(planes[i], 0x30 + layers[i] * 0x20, control[i] & ~0x100U);
    barrier();
    for (lk_u32 i = 0; i < count; ++i)
        if (read_reg(planes[i], 0x30 + layers[i] * 0x20) != (control[i] & ~0x100U))
            return refuse(s, MT6985_DISPLAY_CHANGED);
    s->raw[5] &= ~0x100U;
    return 0;
}

int mt6985_display_present(struct mt6985_display_scanout *s)
{
    int status = validate_scanout(s);
    if (status) return status;
    volatile lk_u32 *dsi = s->view.dsi;
    if (wait_idle(dsi)) return refuse(s, MT6985_DISPLAY_BUSY);
    lk_u32 start = read_reg(dsi, 0), queue = read_reg(dsi, 0x60);
    if (start & ~1U) return refuse(s, MT6985_DISPLAY_START_MODE);
    s->irq_before = read_reg(dsi, 0x0c);
    /* INTSTA is write-zero-to-clear in the corot vendor driver. Consume only
     * our prior CMD_DONE/FRAME_DONE; preserve TE and unrelated status. A new
     * submission must start with FRAME_DONE clear, including on later lines.
     */
    write_reg(dsi, 0x0c, ~0x12U);
    barrier();
    if (read_reg(dsi, 0x0c) & 0x10)
        return refuse(s, MT6985_DISPLAY_FRAME_UNCONFIRMED);
    barrier(); /* Publish rendered pixels before DMA starts (entry D-cache off). */
    /* MT6985 uses CMDQ0=0xd00. BL2_EXT +0x34c20 and the corot kernel both
     * submit this DCS memory-write packet before toggling DSI START.
     */
    write_reg(dsi, 0xd00, 0x002c3909);
    write_reg(dsi, 0x60, (queue & ~0x700ffU) | 0x8001U);
    write_reg(dsi, 0x6c, read_reg(dsi, 0x6c) | (1U << 16));
    lk_u32 offset = s->mutex_id * 0x20;
    /* BL2_EXT +0x3b588..0x3b644 arms the companion DISP/OVL pair first
     * for its dual-pipe scenarios, then the primary pair. The corot kernel's
     * mutex trigger also covers all four register banks.
     */
    if (s->side_active) {
        write_reg(s->view.side_mutex, 8, 0);
        write_reg(s->view.side_mutex, 0x20 + offset, 1);
        write_reg(s->view.side_ovl_mutex, 8, 0);
        write_reg(s->view.side_ovl_mutex, 0x20 + offset, 1);
    }
    write_reg(s->view.mutex, 8, 0);
    write_reg(s->view.mutex, 0x20 + offset, 1);
    write_reg(s->view.ovl_mutex, 8, 0);
    write_reg(s->view.ovl_mutex, 0x20 + offset, 1);
    s->mutex_cfg[0] = s->mutex_cfg[2] = 0;
    if (s->side_active) s->mutex_cfg[1] = s->mutex_cfg[3] = 0;
    barrier();
    write_reg(dsi, 0, start & ~1U);
    barrier();
    write_reg(dsi, 0, start | 1U);
    barrier();
    int idle_status = wait_idle(dsi);
    s->irq_after = read_reg(dsi, 0x0c);
    if (idle_status) return refuse(s, MT6985_DISPLAY_BUSY);
    /* A command-done flag is insufficient for pixel transfer. FRAME_DONE
     * was cleared before START, so only a fresh completion is accepted.
     */
    for (lk_u32 i = 0; i < 2000000U; ++i) {
        s->irq_after = read_reg(dsi, 0x0c);
        if (s->irq_after & 0x10) break;
    }
    if (s->irq_after & (1U << 31)) return refuse(s, MT6985_DISPLAY_BUSY);
    if (!(s->irq_after & 0x10))
        return refuse(s, MT6985_DISPLAY_FRAME_UNCONFIRMED);
    s->refusal = MT6985_DISPLAY_ACCEPTED;
    return 0;
}
