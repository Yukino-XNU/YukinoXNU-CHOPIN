#include <platform/display.h>

/* MT6893 read-only scanout decoder / handoff resolver.
 *
 * Register layout: downstream mtk_disp_ovl.c (ADDR 0x0f40+0x20n, CON 0x30+0x20n,
 * SRC_SIZE 0x38+0x20n, PITCH_MSB 0x40+0x20n, PITCH 0x44+0x20n, SRC_CON 0x2c,
 * ROI 0x20; size pack = (height << 16) | width) and mtk_dsi.c (CON_CTRL 0x10,
 * MODE_CTRL 0x14).  The stock-LK log shows the two horizontal windows of one
 * 1080x2400 framebuffer being fed from addresses that differ by half the line
 * (540 * 4 bytes); the official simplefb join helper is used to combine them.
 */

#define OVL_CON_CLRFMT_MASK (7u << 12)
#define OVL_CON_CLRFMT_RGBA8888 (2u << 12)
#define OVL_CON_CLRFMT_ARGB8888 (3u << 12)
#define OVL_CON_BYTE_SWAP (1u << 24)
#define OVL_CON_RGB_SWAP (1u << 25)

static lk_u32 reg(const struct mt6893_display_io *io, lk_u64 base, lk_u32 offset)
{
    return io->read32(io->context, base + offset);
}

/* Map an OVL CON register to the pixel format of the memory it reads.
 * The stock LK names the observed 0x01002002 encoding eBGRA8888; the official
 * enum's BGRA8888 is the closest byte-order match and is marked provisional
 * until a real device color test. */
static int layer_format(lk_u32 con, enum lk_pixel_format *format, lk_u32 *bpp)
{
    if (con & OVL_CON_RGB_SWAP) return -1;
    lk_u32 code = con & OVL_CON_CLRFMT_MASK;
    int swapped = (con & OVL_CON_BYTE_SWAP) != 0;
    if (code == OVL_CON_CLRFMT_ARGB8888) {
        *format = swapped ? LK_PIXEL_BGRA8888 : LK_PIXEL_RGBA8888;
    } else if (code == OVL_CON_CLRFMT_RGBA8888) {
        /* eBGRA8888 observed at 0x01002002: code 2 + byte swap. */
        *format = swapped ? LK_PIXEL_BGRA8888 : LK_PIXEL_ARGB8888;
    } else {
        return -1;   /* RGB565/RGB888/UYVY/C8 depend on SoC data or modifiers */
    }
    *bpp = 4;
    return 0;
}

static int decode_layer(const struct mt6893_display_io *io, lk_u64 base, lk_u32 index,
                        struct mt6893_display_layer *layer)
{
    lk_u32 con = reg(io, base, MT6893_OVL_LAYER_CON(index));
    lk_u32 size = reg(io, base, MT6893_OVL_LAYER_SRC_SIZE(index));
    lk_u32 msb = reg(io, base, MT6893_OVL_LAYER_PITCH_MSB(index));
    lk_u32 pitch = reg(io, base, MT6893_OVL_LAYER_PITCH(index));
    lk_u32 addr = reg(io, base, MT6893_OVL_LAYER_ADDR(index));
    if (con == 0xFFFFFFFFu || size == 0xFFFFFFFFu || addr == 0xFFFFFFFFu) return -1;
    layer->con = con;
    layer->src_size = size;
    layer->pitch_msb = msb;
    layer->pitch = ((msb & 0xFu) << 16) | (pitch & 0xFFFFu);
    layer->address = addr;
    layer->enabled = 1;
    return 0;
}

static int dsi_state(const struct mt6893_display_io *io, lk_u64 dsi_base,
                     struct mt6893_display_state *state)
{
    state->dsi_con_ctrl = reg(io, dsi_base, MT6893_DSI_CON_CTRL);
    state->dsi_mode_ctrl = reg(io, dsi_base, MT6893_DSI_MODE_CTRL);
    if (state->dsi_con_ctrl == 0xFFFFFFFFu) return MT6893_DISPLAY_ABSENT;
    if (!(state->dsi_con_ctrl & MT6893_DSI_EN)) return MT6893_DISPLAY_DSI_OFF;
    lk_u32 mode = state->dsi_mode_ctrl & 3u;
    state->dsi_video_mode = mode == MT6893_DSI_MODE_SYNC_PULSE ||
                            mode == MT6893_DSI_MODE_SYNC_EVENT ||
                            mode == MT6893_DSI_MODE_BURST;
    return MT6893_DISPLAY_OK;
}

static int in_reservation(lk_u64 base, lk_u64 size,
                          const struct lk_memory_range *reservation)
{
    if (!reservation || !reservation->size || !base || base < reservation->base) return 0;
    if (base > reservation->base + reservation->size) return 0;
    lk_u64 room = reservation->base + reservation->size - base;
    return size <= room;
}

int mt6893_display_probe(const struct mt6893_display_io *io, lk_u64 ovl_base,
                         lk_u64 rdma_base, lk_u64 dsi_base,
                         const struct lk_memory_range *reservation,
                         struct mt6893_display_state *state)
{
    if (!io || !io->read32 || !state || !reservation || !reservation->size) {
        if (state) state->refusal = MT6893_DISPLAY_ABSENT;
        return MT6893_DISPLAY_ABSENT;
    }
    for (lk_u32 i = 0; i < sizeof(*state); ++i) ((unsigned char *)state)[i] = 0;
    state->refusal = MT6893_DISPLAY_ABSENT;
    if (!ovl_base || !dsi_base) return MT6893_DISPLAY_ABSENT;
    int dsi = dsi_state(io, dsi_base, state);
    if (dsi) { state->refusal = dsi; return dsi; }

    state->ovl_src_con = reg(io, ovl_base, MT6893_OVL_SRC_CON);
    state->ovl_roi_size = reg(io, ovl_base, MT6893_OVL_ROI_SIZE);
    for (lk_u32 n = 0; n < MT6893_OVL_LAYERS; ++n) {
        struct mt6893_display_layer *layer = &state->layer[n];
        layer->enabled = (state->ovl_src_con >> n) & 1u;
        if (!layer->enabled) continue;
        if (decode_layer(io, ovl_base, n, layer)) return (state->refusal = MT6893_DISPLAY_ABSENT);
    }
    if (rdma_base) {
        state->rdma_global_con = reg(io, rdma_base, MT6893_RDMA_GLOBAL_CON);
        state->rdma_size_0 = reg(io, rdma_base, MT6893_RDMA_SIZE_CON_0);
        state->rdma_size_1 = reg(io, rdma_base, MT6893_RDMA_SIZE_CON_1);
        state->rdma_address = reg(io, rdma_base, MT6893_RDMA_MEM_START_ADDR);
        state->rdma_pitch = reg(io, rdma_base, MT6893_RDMA_MEM_SRC_PITCH);
    }
    if (!state->dsi_video_mode) return (state->refusal = MT6893_DISPLAY_NO_SOURCE);

    int found = 0;
    struct lk_framebuffer candidate;
    for (lk_u32 n = 0; n < MT6893_OVL_LAYERS; ++n) {
        struct mt6893_display_layer *layer = &state->layer[n];
        if (!layer->enabled) continue;
        lk_u32 width = layer->src_size & 0xFFFFu;
        lk_u32 height = layer->src_size >> 16;
        enum lk_pixel_format format;
        lk_u32 bpp = 0;
        if (!width || !height || !layer->pitch) continue;
        if (layer_format(layer->con, &format, &bpp)) continue;
        if (layer->pitch < width * bpp || (layer->pitch & 3u) || (layer->address & 3u)) continue;
        lk_u64 size = (lk_u64)layer->pitch * height;
        if (!in_reservation(layer->address, size, reservation)) continue;
        if (layer->src_size != state->ovl_roi_size || !state->ovl_roi_size) continue;
        if (found) return (state->refusal = MT6893_DISPLAY_AMBIGUOUS);
        candidate = (struct lk_framebuffer){
            .base = layer->address, .size = size,
            .width = width, .height = height, .stride = layer->pitch, .format = format,
        };
        ++found;
    }
    if (!found) return (state->refusal = MT6893_DISPLAY_NO_SOURCE);
    if (lk_simplefb_validate(&candidate)) return (state->refusal = MT6893_DISPLAY_INCONSISTENT);
    state->candidate = candidate;
    state->windows = 1;
    state->window[0] = candidate;
    state->refusal = MT6893_DISPLAY_OK;
    return 0;
}

int mt6893_display_handoff(const struct mt6893_display_io *io,
                           const lk_u64 *ovl_bases, lk_u32 ovl_count,
                           lk_u64 dsi_base,
                           const struct lk_memory_range *reservation,
                           struct mt6893_display_state *state)
{
    if (!io || !io->read32 || !state || !reservation || !reservation->size ||
        !ovl_bases || !ovl_count || ovl_count > 6) {
        if (state) state->refusal = MT6893_DISPLAY_ABSENT;
        return MT6893_DISPLAY_ABSENT;
    }
    for (lk_u32 i = 0; i < sizeof(*state); ++i) ((unsigned char *)state)[i] = 0;
    state->refusal = MT6893_DISPLAY_ABSENT;
    if (!dsi_base) return MT6893_DISPLAY_ABSENT;
    int dsi = dsi_state(io, dsi_base, state);
    if (dsi) { state->refusal = dsi; return dsi; }

    lk_u32 roi_width = 0, roi_height = 0;
    for (lk_u32 b = 0; b < ovl_count; ++b) {
        lk_u64 base = ovl_bases[b];
        lk_u32 src_con = reg(io, base, MT6893_OVL_SRC_CON);
        lk_u32 roi = reg(io, base, MT6893_OVL_ROI_SIZE);
        if (src_con == 0xFFFFFFFFu || roi == 0xFFFFFFFFu) return (state->refusal = MT6893_DISPLAY_ABSENT);
        if (roi) {
            lk_u32 w = roi & 0xFFFFu, h = roi >> 16;
            if (!roi_width) { roi_width = w; roi_height = h; state->ovl_roi_size = roi; }
            else if (roi_width != w || roi_height != h) return (state->refusal = MT6893_DISPLAY_INCONSISTENT);
        }
        for (lk_u32 n = 0; n < MT6893_OVL_LAYERS; ++n) {
            if (!((src_con >> n) & 1u)) continue;
            if (state->layer_count >= sizeof(state->layer) / sizeof(state->layer[0]))
                return (state->refusal = MT6893_DISPLAY_INCONSISTENT);
            struct mt6893_display_layer *layer = &state->layer[state->layer_count];
            layer->enabled = 1;
            layer->ovl_base_index = b;
            if (decode_layer(io, base, n, layer)) return (state->refusal = MT6893_DISPLAY_ABSENT);
            ++state->layer_count;
        }
    }
    if (!state->dsi_video_mode) return (state->refusal = MT6893_DISPLAY_NO_SOURCE);
    if (!roi_width || !roi_height) return (state->refusal = MT6893_DISPLAY_NO_SOURCE);

    /* 1) Two horizontal windows of one logical framebuffer. */
    for (lk_u32 i = 0; i < state->layer_count; ++i) {
        for (lk_u32 j = i + 1; j < state->layer_count; ++j) {
            struct mt6893_display_layer *left = &state->layer[i];
            struct mt6893_display_layer *right = &state->layer[j];
            lk_u32 lw = left->src_size & 0xFFFFu, lh = left->src_size >> 16;
            lk_u32 rw = right->src_size & 0xFFFFu, rh = right->src_size >> 16;
            enum lk_pixel_format lfmt, rfmt;
            lk_u32 lbpp = 0, rbpp = 0;
            if (layer_format(left->con, &lfmt, &lbpp) || layer_format(right->con, &rfmt, &rbpp))
                continue;
            if (lfmt != rfmt || lbpp != rbpp || left->pitch != right->pitch) continue;
            if (lh != roi_height || rh != roi_height || lw + rw != roi_width) continue;
            if (left->pitch < roi_width * lbpp || (left->pitch & 3u)) continue;
            if (right->address != left->address + lw * lbpp) continue;
            lk_u64 size = (lk_u64)left->pitch * roi_height;
            if (!in_reservation(left->address, size, reservation)) continue;
            struct lk_framebuffer lf = {.base = left->address, .size = size,
                                        .width = lw, .height = roi_height,
                                        .stride = left->pitch, .format = lfmt};
            struct lk_framebuffer rf = {.base = right->address, .size = size,
                                        .width = rw, .height = roi_height,
                                        .stride = left->pitch, .format = rfmt};
            struct lk_framebuffer canvas;
            if (lk_simplefb_join_horizontal(&lf, &rf, roi_width, &canvas))
                return (state->refusal = MT6893_DISPLAY_JOIN_FAILED);
            if (lk_simplefb_validate(&canvas)) return (state->refusal = MT6893_DISPLAY_INCONSISTENT);
            state->window[0] = lf;
            state->window[1] = rf;
            state->windows = 2;
            state->candidate = canvas;
            state->refusal = MT6893_DISPLAY_OK;
            return 0;
        }
    }

    /* 2) A single full-screen layer (previous behaviour). */
    int found = 0;
    for (lk_u32 i = 0; i < state->layer_count; ++i) {
        struct mt6893_display_layer *layer = &state->layer[i];
        lk_u32 width = layer->src_size & 0xFFFFu, height = layer->src_size >> 16;
        enum lk_pixel_format format;
        lk_u32 bpp = 0;
        if (layer_format(layer->con, &format, &bpp)) continue;
        if (!width || !height || layer->pitch < width * bpp) continue;
        lk_u64 size = (lk_u64)layer->pitch * height;
        if (!in_reservation(layer->address, size, reservation)) continue;
        if (layer->src_size != state->ovl_roi_size) continue;
        if (found) return (state->refusal = MT6893_DISPLAY_AMBIGUOUS);
        state->candidate = (struct lk_framebuffer){
            .base = layer->address, .size = size,
            .width = width, .height = height, .stride = layer->pitch, .format = format,
        };
        state->window[0] = state->candidate;
        state->windows = 1;
        found = 1;
    }
    if (!found) return (state->refusal = MT6893_DISPLAY_NO_SOURCE);
    if (lk_simplefb_validate(&state->candidate))
        return (state->refusal = MT6893_DISPLAY_INCONSISTENT);
    state->refusal = MT6893_DISPLAY_OK;
    return 0;
}
