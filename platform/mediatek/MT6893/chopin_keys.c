#include <platform/chopin_keys.h>
#include <lk/memu.h>
#include <lk/memory_map.h>

int chopin_keypad_init(struct chopin_keypad *k, const struct lk_fdt *tree)
{
    if (!k || !tree) return -1;
    struct lk_memory_range r[1] = {{0, 0}};
    lk_u32 n = 0;
    if (lk_fdt_root_resources(tree, "mediatek,kp", CHOPIN_KP_BASE, r, 1, &n) ||
        n != 1 || r[0].base != CHOPIN_KP_BASE || r[0].size < 0x18 ||
        (r[0].base & 1)) return -1;
    k->base = (volatile unsigned short *)(lk_uptr)r[0].base;
    k->base_address = r[0].base;
    return 0;
}

int chopin_keypad_sample(const struct chopin_keypad *k, lk_u32 *pressed,
                         lk_u32 *raw_mem1)
{
    if (!k || !k->base || !pressed) return -1;
    /* Stable read of the scan memory.  Only MEM1 is needed for volume keys,
     * but read MEM1..5 as the stock driver does; all reads are 16-bit. */
#ifdef LK_CHOPIN_QEMU_KEYPAD_SIM
    static unsigned qemu_samples;
    unsigned short m1 = 0xFFFFu;
#ifdef LK_CHOPIN_QEMU_KEYPAD_NOKEY
    /* no synthetic press */
#else
    if (qemu_samples >= 4 && qemu_samples <= 12) m1 = 0xFDFEu;
#endif
    ++qemu_samples;
    (void)k;
#else
    volatile unsigned short *b = k->base;
    unsigned short m1 = b[CHOPIN_KP_MEM1 / 2];
    (void)b[CHOPIN_KP_MEM2 / 2];
    (void)b[CHOPIN_KP_MEM3 / 2];
    (void)b[CHOPIN_KP_MEM4 / 2];
    (void)b[CHOPIN_KP_MEM5 / 2];
#endif
    /* Active-low bits: 0 = pressed.  hw index 0 = VOLUMEUP, 1 = VOLUMEDOWN. */
    lk_u32 p = 0;
    if (!(m1 & (1u << 0))) p |= LK_KEY_UP;
    if (!(m1 & (1u << 1))) p |= LK_KEY_DOWN;
    *pressed = p;
    if (raw_mem1) *raw_mem1 = m1;
    return 0;
}
