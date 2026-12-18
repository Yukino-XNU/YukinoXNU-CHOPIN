#include <lk/endian.h>
#include <platform/bootinfo.h>

/* MediaTek atag,videolfb: native little-endian tag, cross-checked against the
 * separate big-endian chosen cells and against the reserved-memory carveout by
 * the device policy.  Mirrors the MT6985 producer contract; chopin differs in
 * what the extra chosen cells mean, so they are decoded separately below. */

int mt6893_boot_framebuffer(const struct lk_fdt *tree, struct mt6893_boot_framebuffer *info)
{
    if (!tree || !info) return -1;
    const unsigned char *tag;
    lk_u32 length;
    if (lk_fdt_chosen_property(tree, "atag,videolfb", &tag, &length)) return -1;
    /* 20 scalar bytes plus at least a one-character NUL-terminated name. */
    if (length < 22 || length > 4096) return -1;
    struct mt6893_boot_framebuffer value = {
        .base = (lk_u64)lk_read_le32(tag) | ((lk_u64)lk_read_le32(tag + 4) << 32),
        .panel_flags = lk_read_le32(tag + 8),
        .fps_x100 = lk_read_le32(tag + 12),
        .size = lk_read_le32(tag + 16),
        .panel_name = (const char *)tag + 20,
    };
    lk_u32 name_length = 0;
    while (name_length < length - 20 && name_length < 128 && tag[20 + name_length]) {
        if (tag[20 + name_length] < 32 || tag[20 + name_length] > 126) return -1;
        ++name_length;
    }
    if (!name_length || name_length >= length - 20 || name_length == 128) return -1;
    if (!value.base || !value.size || value.size > ~(lk_u64)0 - value.base) return -1;
    value.panel_name_size = name_length;
    *info = value;
    return 0;
}

int mt6893_boot_runtime_framebuffer(const struct lk_fdt *tree,
                                    struct mt6893_runtime_framebuffer *info)
{
    if (!tree || !info) return -1;
    lk_u64 low, high, size, fps;
    if (lk_fdt_chosen_u64(tree, "atag,videolfb-fb_base_l", &low) ||
        lk_fdt_chosen_u64(tree, "atag,videolfb-fb_base_h", &high) ||
        lk_fdt_chosen_u64(tree, "atag,videolfb-vramSize", &size) ||
        lk_fdt_chosen_u64(tree, "atag,videolfb-fps", &fps)) return -1;
    if (low > 0xffffffffULL || high > 0xffffffffULL || fps > 0xffffffffULL ||
        !size || size > ~(lk_u64)0 - ((high << 32) | low)) return -1;
    *info = (struct mt6893_runtime_framebuffer){
        .base = (high << 32) | low,
        .size = size,
        .fps = (lk_u32)fps,
    };
    return 0;
}
