#include <lk/platform.h>
#include <lk/hardware.h>
#include <lk/smp.h>
#include <lk/xnu.h>
#include <lk/types.h>

/* QEMU virt's PL011. This address is not shared with physical phone platforms. */
#define PL011_BASE ((lk_uptr)0x09000000)
#define PL011_DR 0x00
#define PL011_FR 0x18
#define PL011_TXFF (1U << 5)

void lk_platform_xnu_profile(struct lk_xnu_profile *profile)
{
    profile->model = "YukinoXNU QEMU virt";
    profile->compatible = "qemu,virt";
    profile->unavailable = "QEMU virt XNU platform port missing";
}

static void putchar_uart(char ch)
{
    volatile lk_u32 *flags = (volatile lk_u32 *)(PL011_BASE + PL011_FR);
    volatile lk_u32 *data = (volatile lk_u32 *)(PL011_BASE + PL011_DR);
    for (unsigned int retries = 0; retries < 1000000; ++retries) {
        if (!(*flags & PL011_TXFF)) {
            *data = (unsigned char)ch;
            return;
        }
    }
}

void lk_platform_puts(const char *text)
{
    while (*text) {
        if (*text == '\n') {
            putchar_uart('\r');
        }
        putchar_uart(*text++);
    }
}

int lk_platform_reserved(const struct lk_fdt *tree, struct lk_memory_range *ranges,
                          lk_u32 capacity, lk_u32 *count)
{
    (void)tree;
    (void)ranges;
    (void)capacity;
    if (!count) return -1;
    *count = 0;
    return 0;
}

void lk_platform_hardware_layout(struct lk_hardware_layout *layout)
{
    /* virt has no selected hardware inventory backend. No FDT fallback. */
    *layout = (struct lk_hardware_layout){0};
}

int lk_platform_smp_config(lk_u32 hardware_pes, struct lk_smp_config *config)
{
    (void)hardware_pes; (void)config;
    /* The dedicated QEMU fixture explicitly supplies its synthetic topology. */
    return -1;
}
#ifdef LK_DIAGNOSTIC_RNG
#include <lk/secure_rng.h>
int lk_platform_secure_rng_config(const struct lk_fdt *tree, struct lk_secure_rng_config *cfg)
{
    (void)tree;
    if (cfg) *cfg = (struct lk_secure_rng_config){0};
    return -1; /* Test firmware is never advertised as a real entropy source. */
}
#endif
