#include <lk/entropy.h>
#include <kern/debug.h>
#include <libkern/libkern.h>
#include <lk/xnu_random.h>
#include <lk/secure_rng.h>
#include <pexpert/device_tree.h>
#include <machine/machine_routines.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
extern unsigned long ml_io_map(unsigned long, unsigned long);

static int firmware_source;
static lk_u64 trng_base;

int lk_platform_entropy_word(lk_u64 *value)
{
    if (!value || !trng_base) return -2;
    volatile lk_u32 *base = (volatile lk_u32 *)(lk_uptr)trng_base;
    lk_u32 ctrl = base[0];
    if (!(ctrl & (1u << 0))) base[0] = ctrl | (1u << 0);
    for (lk_u32 attempt = 0; attempt < 100000; ++attempt) {
        ctrl = base[0];
        if (ctrl & (1u << 31)) {
            lk_u32 word = base[2];
            if (word == 0 || word == 0xffffffffu) return -1;
            *value = word;
            return 0;
        }
    }
    return -1;
}


void yukino_random_init(void)
{
    DTEntry node; const void *value; unsigned size;
    lk_secure_rng_configure(NULL);
    if (SecureDTLookupEntry(NULL, "/yukino-entropy", &node) != kSuccess) return;
    if (SecureDTGetProperty(node, "compatible", &value, &size) != kSuccess)
        panic("YukinoXNU: entropy protocol missing");
    if (size == sizeof("mediatek,mt6893-trng") &&
        !memcmp(value, "mediatek,mt6893-trng", size)) {
        const uint64_t *reg;
        if (SecureDTGetProperty(node, "reg", (const void **)&reg, &size) != kSuccess || size != 16)
            panic("YukinoXNU: MT6893 TRNG reg missing");
        trng_base = reg[0] ? ml_io_map(reg[0], reg[1]) : 0;
        if (!trng_base) panic("YukinoXNU: MT6893 TRNG base missing");
        firmware_source = 1;
        return;
    }
    int is_mt6985 = size == sizeof("mediatek,mt6985-sec-rng") &&
                    !memcmp(value, "mediatek,mt6985-sec-rng", size);
    int is_mt6893 = size == sizeof("mediatek,mt6893-sec-rng") &&
                    !memcmp(value, "mediatek,mt6893-sec-rng", size);
    if (!is_mt6985 && !is_mt6893)
        panic("YukinoXNU: unsupported firmware entropy protocol");
    struct lk_secure_rng_config cfg;
    if (SecureDTGetProperty(node, "method-fid", &value, &size) != kSuccess || size != 4)
        panic("YukinoXNU: firmware entropy FID missing");
    memcpy(&cfg.fid, value, 4);
    if (SecureDTGetProperty(node, "argument", &value, &size) != kSuccess || size != 4)
        panic("YukinoXNU: firmware entropy argument missing");
    memcpy(&cfg.argument, value, 4);
    if (lk_secure_rng_configure(&cfg)) panic("YukinoXNU: firmware entropy protocol refused");
    firmware_source = 1;
}

void yukino_random_require(void *output, __SIZE_TYPE__ size)
{
    if (lk_entropy_fill(output, size))
        panic("YukinoXNU: hardware random source unavailable");
}

void yukino_random_uniform(lk_u64 bound, lk_u64 *value)
{
    if (lk_entropy_uniform(bound, value))
        panic("YukinoXNU: hardware random uniform failed");
}

void yukino_random_bootstrap(void)
{
    unsigned char probe[LK_ENTROPY_SEED_SIZE];
    if (lk_entropy_seed(probe))
        panic("YukinoXNU: hardware random bootstrap failed");
    lk_entropy_clear(probe);
    printf("YukinoXNU: hardware random bootstrap ready (%s; corecrypto absent)\n",
           firmware_source ? "firmware/RNDRRS" : "RNDRRS");
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
