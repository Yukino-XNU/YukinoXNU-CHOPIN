#include <lk/xnu.h>

lk_u64 lk_xnu_arch_affinity(void)
{
    lk_u64 value;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(value));
    return value & LK_MPIDR_AFFINITY_MASK;
}

int lk_xnu_arch_check(void)
{
    lk_u64 level, control, features;
    __asm__ volatile("mrs %0, CurrentEL; mrs %1, id_aa64mmfr0_el1" : "=r"(level), "=r"(features));
    lk_u32 granule = (features >> 20) & 15;
    if (granule != 1 && granule != 2) return -1; /* 16KiB, optionally LPA2. */
    if (level == 4) __asm__ volatile("mrs %0, sctlr_el1" : "=r"(control));
    else if (level == 8) {
        lk_u64 hcr;
        __asm__ volatile("mrs %0, sctlr_el2; mrs %1, hcr_el2" : "=r"(control), "=r"(hcr));
        if (hcr & ((1ULL << 34) | (1ULL << 27) | 1)) return -1; /* VHE/TGE/stage 2. */
    } else return -1;
    return control & (5U | (1U << 25)) ? -1 : 0;
}
