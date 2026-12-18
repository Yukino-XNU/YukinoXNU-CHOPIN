#pragma once

#include <lk/fdt.h>

/* MediaTek atag,videolfb decoding (shared by MTK SoCs).
 *
 * The tag is a native little-endian struct written by the stock LK:
 *   +0  u32 base_low      +4  u32 base_high
 *   +8  u32 panel_flags   +12 u32 fps_x100
 *   +16 u32 reserved_size +20 NUL-terminated panel driver name (printable)
 * All scalar values are read with lk_read_le32, unlike the surrounding chosen
 * properties, which are big-endian FDT cells.
 *
 * This describes the framebuffer reservation only: it carries no width,
 * height, stride or pixel format, and it is not the Android runtime fb.
 */
struct mt6893_boot_framebuffer {
    lk_u64 base, size;
    lk_u32 panel_flags, fps_x100;
    const char *panel_name;
    lk_u32 panel_name_size;
};

int mt6893_boot_framebuffer(const struct lk_fdt *tree, struct mt6893_boot_framebuffer *info);

/* The separate big-endian chosen cells, which on chopin describe the Android
 * runtime scanout (a different window than the LK reservation). They are
 * reported for diagnostics only and are never used as a handoff address.
 */
struct mt6893_runtime_framebuffer {
    lk_u64 base, size;
    lk_u32 fps;
};

int mt6893_boot_runtime_framebuffer(const struct lk_fdt *tree,
                                    struct mt6893_runtime_framebuffer *info);
