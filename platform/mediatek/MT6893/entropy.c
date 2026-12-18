#include <lk/entropy.h>
#include <lk/boot.h>
#include <lk/fdt.h>
#include <lk/memory_map.h>
#include <platform/mt6893_io.h>

static lk_u32 rd32(void *ctx, lk_u64 address)
{
    (void)ctx;
    return *(volatile lk_u32 *)(lk_uptr)address;
}
static void wr32(void *ctx, lk_u64 address, lk_u32 value)
{
    (void)ctx;
    *(volatile lk_u32 *)(lk_uptr)address = value;
}
/* Strong platform provider.  Only accepts an FDT-validated MT6893 TRNG node;
 * the hardware driver's READY/all-zero/all-ones checks remain authoritative. */
int lk_platform_entropy_word(lk_u64 *value)
{
    if (!value || !lk_boot_status.args[0]) return -2;
    struct lk_fdt tree;
    if (lk_fdt_open((const void *)(lk_uptr)lk_boot_status.args[0],
                    LK_FDT_MAX_SIZE, &tree)) return -2;
    struct lk_memory_range range[1];
    lk_u32 count = 0;
    if (lk_fdt_root_resources(&tree, "mediatek,trng", MT6893_TRNG_BASE,
                              range, 1, &count) || count != 1 ||
        range[0].base != MT6893_TRNG_BASE || range[0].size < 0x1000)
        return -2;
    struct mt6893_io io = {.read32 = rd32, .write32 = wr32};
    lk_u32 words[2] = {0, 0};
    int status = mt6893_trng_read(&io, MT6893_TRNG_BASE, words, 2, 100000);
    if (status) return status == -2 ? -1 : -1;
    *value = (lk_u64)words[0] | ((lk_u64)words[1] << 32);
    return 0;
}
