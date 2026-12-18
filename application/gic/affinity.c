#include <lk/gic.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

int lk_gicr_lookup(const volatile void *mapping, lk_u64 size, lk_u64 mpidr,
                    lk_gic_reader reader, lk_u64 *offset)
{
    if (!mapping || !offset || !reader || size < 0x20000 || size > 0x10000000 ||
        (lk_uptr)mapping > ~(lk_uptr)0 - size) return -1;
    lk_u32 affinity = ((lk_u32)mpidr & 0xffffff) | ((lk_u32)(mpidr >> 8) & 0xff000000);
    const volatile unsigned char *base = mapping;
    for (lk_u64 at = 0; size - at >= 0x20000;) {
        lk_u32 low, high;
        if (reader((const volatile lk_u32 *)(base + at + 8), &low) ||
            reader((const volatile lk_u32 *)(base + at + 12), &high)) return -1;
        lk_u64 stride = low & 2 ? 0x40000 : 0x20000;
        if (stride > size - at) return -1;
        if (high == affinity) { *offset = at; return 0; }
        if (low & 16) break;
        at += stride;
    }
    return -1;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
