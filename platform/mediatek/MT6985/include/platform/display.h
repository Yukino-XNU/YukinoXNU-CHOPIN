#pragma once

#include <lk/simplefb.h>
#include <lk/memory_map.h>

struct mt6985_display_resources {
    struct lk_memory_range ovl, dsi, mutex, ovl_mutex, side_mutex, side_ovl_mutex, side_ovl;
};

struct mt6985_display_view {
    volatile lk_u32 *ovl, *dsi, *mutex, *ovl_mutex, *side_mutex, *side_ovl_mutex, *side_ovl;
};

enum mt6985_display_refusal {
    MT6985_DISPLAY_ACCEPTED, MT6985_DISPLAY_OVL_OFF, MT6985_DISPLAY_LAYERS,
    MT6985_DISPLAY_EXT_LAYERS, MT6985_DISPLAY_DSI_OFF, MT6985_DISPLAY_DSI_MODE,
    MT6985_DISPLAY_LAYOUT, MT6985_DISPLAY_FORMAT, MT6985_DISPLAY_BOUNDS,
    MT6985_DISPLAY_MUTEX, MT6985_DISPLAY_CHANGED, MT6985_DISPLAY_BUSY,
    MT6985_DISPLAY_START_MODE, MT6985_DISPLAY_FRAME_UNCONFIRMED,
};

struct mt6985_display_scanout {
    struct mt6985_display_view view;
    struct lk_framebuffer framebuffer;
    struct lk_framebuffer companion, canvas;
    struct lk_memory_range reservation;
    lk_u32 canvas_valid, companion_layer;
    lk_u32 raw[28]; /* OVL controls/layer geometry/address, DSI, mutex, RDMA evidence. */
    lk_u32 layer, mutex_id, irq_before, irq_after;
    lk_u32 side_active, mutex_mod[4][2], mutex_sof[4], mutex_cfg[4];
    enum mt6985_display_refusal refusal;
    int valid;
};

/* Inherited boot display, highest physical layer of OVL0 only. These functions do not initialize
 * clocks, routing, DSC, PHY, panel power or backlight. Resource/capture operations
 * perform no writes. All mappings must span the validated 0x1000-byte resources.
 */
int mt6985_display_resources(const struct lk_fdt *tree, struct mt6985_display_resources *resources);
int mt6985_display_capture(const struct mt6985_display_view *view,
                          const struct lk_memory_range *reserved,
                          struct mt6985_display_scanout *scanout);
/* Read the companion OVL and accept a full canvas only when both source
 * windows provably reference the same backing buffer at the expected offset.
 * Failure leaves the existing primary scanout usable and output untouched.
 */
int mt6985_display_canvas(struct mt6985_display_scanout *scanout,
                          lk_u32 width, lk_u32 height, struct lk_framebuffer *canvas);
/* Adopt BGRX pixels without interpreting their unused high byte as alpha.
 * Only the validated primary/companion layer AEN bits are changed. */
int mt6985_display_opaque(struct mt6985_display_scanout *scanout);
/* Re-arm the inherited single-frame mutex path and DCS memory-write packet.
 * An already configured companion pipe is armed first, as in BL2_EXT.
 * No CON_CTRL write: corot's verified handoff does not latch bit 1.
 * Prior CMD_DONE/FRAME_DONE are acknowledged with W0C before each START;
 * TE and all unrelated status are preserved. Busy waits are bounded. Zero requires a newly observed DSI FRAME_DONE;
 * -5 means completion could not be confirmed. Neither proves panel visibility.
 */
int mt6985_display_present(struct mt6985_display_scanout *scanout);

const char *mt6985_display_refusal_name(enum mt6985_display_refusal reason);
#ifdef LK_DEBUG
/* Read-only bank/layer evidence, independent of adoption/refusal. */
void mt6985_display_debug_dump(const struct mt6985_display_view *view);
void mt6985_display_debug_submission(const struct mt6985_display_scanout *scanout);
#endif
