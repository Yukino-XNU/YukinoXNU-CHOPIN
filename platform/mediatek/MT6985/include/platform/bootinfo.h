#pragma once

#include <lk/fdt.h>

struct mt6985_boot_framebuffer {
    lk_u64 base, size;
    lk_u32 panel_flags, fps_x100;
    const char *panel_name;
    lk_u32 panel_name_size;
};

/* Decode the native little-endian tag and cross-check the separate BE cells.
 * This describes the reserved window, not its pixel format or scanout stride.
 */
int mt6985_boot_framebuffer(const struct lk_fdt *tree, struct mt6985_boot_framebuffer *info);
