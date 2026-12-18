#include <lk/endian.h>
#include <platform/bootinfo.h>

int mt6985_boot_framebuffer(const struct lk_fdt *tree, struct mt6985_boot_framebuffer *info)
{
    if (!tree || !info) return -1;
    const unsigned char *tag;
    lk_u32 length;
    int status = lk_fdt_chosen_property(tree, "atag,videolfb", &tag, &length);
    if (status) return status;
    /* Producer: stock lk payload +0x5a670; consumer: corot-t-oss tag_videolfb.
     * The first 20 bytes are scalar fields. A terminated panel name follows;
     * the producer may append padding after its NUL, which is not name data.
     */
    if (length < 21) return -1;
    struct mt6985_boot_framebuffer value = {
        .base = lk_read_le32(tag) | ((lk_u64)lk_read_le32(tag + 4) << 32),
        .panel_flags = lk_read_le32(tag + 8), .fps_x100 = lk_read_le32(tag + 12),
        .size = lk_read_le32(tag + 16), .panel_name = (const char *)tag + 20,
    };
    lk_u32 name_length = 0;
    while (name_length < length - 20 && name_length < 128 && tag[20 + name_length]) {
        if (tag[20 + name_length] < 32 || tag[20 + name_length] > 126) return -1;
        ++name_length;
    }
    if (!name_length || name_length == length - 20 || name_length == 128 ||
        !value.base || !value.size || value.size > ~(lk_u64)0 - value.base) return -1;
    value.panel_name_size = name_length;
    lk_u64 low, high, size;
    if (lk_fdt_chosen_u64(tree, "atag,videolfb-fb_base_l", &low) ||
        lk_fdt_chosen_u64(tree, "atag,videolfb-fb_base_h", &high) ||
        lk_fdt_chosen_u64(tree, "atag,videolfb-vramSize", &size) ||
        low > 0xffffffffULL || high > 0xffffffffULL ||
        value.base != ((high << 32) | low) || value.size != size) return -1;
    *info = value;
    return 0;
}
