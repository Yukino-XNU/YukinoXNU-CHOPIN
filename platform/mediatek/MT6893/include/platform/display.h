#pragma once

#include <lk/memory_map.h>
#include <lk/simplefb.h>
#include <lk/types.h>

/* MT6893 read-only display scanout decoder.
 *
 * Register offsets come from the device's downstream kernel drivers
 * (mtk_disp_ovl.c / mtk_disp_rdma.c / mtk_dsi.c, mt6885/MT6893 paths) and the
 * observed stock-LK log: two horizontal OVL windows of 540x2400 over a
 * 1080x2400 canvas, pitch 4352, OVL fmt=0x01002002 (stock LK calls it
 * eBGRA8888).  MT6985 offsets are not reused.
 *
 * The decoder only reads; it never programs a panel, clock, power domain or
 * controller register, and it never hardcodes a scanout address from one boot.
 */
struct mt6893_display_io {
    void *context;
    lk_u32 (*read32)(void *context, lk_u64 address);
};

#define MT6893_OVL_SRC_CON 0x002cu
#define MT6893_OVL_ROI_SIZE 0x0020u
#define MT6893_OVL_LAYER_CON(n) (0x0030u + 0x20u * (n))
#define MT6893_OVL_LAYER_SRC_SIZE(n) (0x0038u + 0x20u * (n))
#define MT6893_OVL_LAYER_OFFSET(n) (0x003cu + 0x20u * (n))
#define MT6893_OVL_LAYER_PITCH_MSB(n) (0x0040u + 0x20u * (n))
#define MT6893_OVL_LAYER_PITCH(n) (0x0044u + 0x20u * (n))
#define MT6893_OVL_LAYER_ADDR(n) (0x0f40u + 0x20u * (n))
#define MT6893_OVL_LAYERS 4u

#define MT6893_RDMA_GLOBAL_CON 0x0010u
#define MT6893_RDMA_SIZE_CON_0 0x0014u
#define MT6893_RDMA_SIZE_CON_1 0x0018u
#define MT6893_RDMA_MEM_START_ADDR 0x0f00u
#define MT6893_RDMA_MEM_SRC_PITCH 0x002cu
#define MT6893_RDMA_ENGINE_EN (1u << 0)
#define MT6893_RDMA_MODE_MEMORY (1u << 1)

#define MT6893_DSI_CON_CTRL 0x0010u
#define MT6893_DSI_MODE_CTRL 0x0014u
#define MT6893_DSI_EN (1u << 1)
#define MT6893_DSI_MODE_SYNC_PULSE 1u
#define MT6893_DSI_MODE_SYNC_EVENT 2u
#define MT6893_DSI_MODE_BURST 3u

enum mt6893_display_refusal {
    MT6893_DISPLAY_OK = 0,
    MT6893_DISPLAY_ABSENT = -2,
    MT6893_DISPLAY_DSI_OFF = -3,
    MT6893_DISPLAY_NO_SOURCE = -4,
    MT6893_DISPLAY_AMBIGUOUS = -5,
    MT6893_DISPLAY_FORMAT = -6,
    MT6893_DISPLAY_BOUNDS = -7,
    MT6893_DISPLAY_INCONSISTENT = -8,
    MT6893_DISPLAY_JOIN_FAILED = -9,
};

struct mt6893_display_layer {
    lk_u32 con, src_size, pitch_msb, pitch, address;
    lk_u32 ovl_base_index;
    int enabled;
};

struct mt6893_display_state {
    lk_u32 dsi_con_ctrl, dsi_mode_ctrl;
    lk_u32 ovl_src_con, ovl_roi_size;
    struct mt6893_display_layer layer[MT6893_OVL_LAYERS * 6u];
    lk_u32 layer_count;
    lk_u32 rdma_global_con, rdma_size_0, rdma_size_1;
    lk_u32 rdma_address, rdma_pitch;
    int dsi_video_mode;
    int refusal;
    int windows;
    struct lk_framebuffer window[2];
    struct lk_framebuffer candidate;
};

/* Single full-screen OVL layer (kept for the existing tests/plumbing). */
int mt6893_display_probe(const struct mt6893_display_io *io, lk_u64 ovl_base,
                         lk_u64 rdma_base, lk_u64 dsi_base,
                         const struct lk_memory_range *reservation,
                         struct mt6893_display_state *state);

/* Full display handoff: probe every known OVL block, then resolve either a
 * single full-screen layer or the two horizontal windows of one logical
 * framebuffer (left/right).  The two windows are joined with the official
 * lk_simplefb_join_horizontal() so no geometry is invented here. */
int mt6893_display_handoff(const struct mt6893_display_io *io,
                           const lk_u64 *ovl_bases, lk_u32 ovl_count,
                           lk_u64 dsi_base,
                           const struct lk_memory_range *reservation,
                           struct mt6893_display_state *state);
