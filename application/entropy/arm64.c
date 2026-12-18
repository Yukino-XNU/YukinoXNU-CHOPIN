#include <lk/entropy.h>
#include <lk/secure_rng.h>

__attribute__((weak)) int lk_platform_entropy_word(lk_u64 *value)
{
    (void)value;
    return -2;
}
int lk_entropy_word(lk_u64 *value)
{
    lk_u64 features, result;
    lk_u32 available;
    __asm__ volatile("mrs %0, id_aa64isar0_el1" : "=r"(features));
    if (!value) return -2;
    int platform = lk_platform_entropy_word(value);
    if (!platform) return 0;
    if (platform == -1) return -1;
    if (lk_secure_rng_enabled()) return lk_secure_rng_word(value);
    if (((features >> 60) & 15) != 1) return -2;
    /* FEAT_RNG RNDRRS reseeds its DRBG before returning. Numeric sysreg syntax
     * permits the generic ARMv8 build; feature detection precedes execution. */
    /* Darwin's assembler treats ';' as a comment, unlike the ELF target. */
    __asm__ volatile("mrs %0, S3_3_C2_C4_1\n\tcset %w1, ne"
                     : "=r"(result), "=r"(available) : : "cc");
    if (!available) return -1;
    *value = result;
    return 0;
}
