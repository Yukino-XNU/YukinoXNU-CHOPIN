#pragma once
#include <lk/types.h>

/* Single reads only. A precise synchronous fault at the marked load/MRS
 * returns -1 without modifying output; other exceptions remain fatal.
 * A trap routed to firmware at a higher EL cannot be recovered here.
 */
int lk_probe_read32(const volatile lk_u32 *address, lk_u32 *value)
    __attribute__((visibility("hidden")));
int lk_probe_read16(const volatile __UINT16_TYPE__ *address, lk_u32 *value)
    __attribute__((visibility("hidden")));
int lk_probe_write32(volatile lk_u32 *address, lk_u32 value)
    __attribute__((visibility("hidden")));
int lk_probe_dsu110(lk_u64 *value) __attribute__((visibility("hidden")));
