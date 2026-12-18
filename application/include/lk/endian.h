#pragma once
#include <lk/types.h>

/* Ordinary immutable RAM, never MMIO. Aligned words avoid four separate byte
 * transactions with the current MMU-off boot state. Unaligned blobs retain
 * byte loads, so strict-alignment ARM entry does not gain new fault sites.
 */
typedef lk_u32 lk_endian_word __attribute__((may_alias));
static inline lk_u32 lk_read_be32(const unsigned char *p)
{
    if (!((lk_uptr)p & 3)) {
        /* Preserve access width under -mstrict-align: otherwise GCC may
         * merge this branch with the fallback and emit four byte loads.
         */
        lk_u32 value = *(const volatile lk_endian_word *)p;
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        return __builtin_bswap32(value);
#else
        return value;
#endif
    }
    return ((lk_u32)p[0] << 24) | ((lk_u32)p[1] << 16) | ((lk_u32)p[2] << 8) | p[3];
}
static inline lk_u32 lk_read_le32(const unsigned char *p)
{
    if (!((lk_uptr)p & 3)) {
        lk_u32 value = *(const volatile lk_endian_word *)p;
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        return value;
#else
        return __builtin_bswap32(value);
#endif
    }
    return p[0] | ((lk_u32)p[1] << 8) | ((lk_u32)p[2] << 16) | ((lk_u32)p[3] << 24);
}

static inline lk_u64 lk_read_le64(const unsigned char *p)
{
    return lk_read_le32(p) | ((lk_u64)lk_read_le32(p + 4) << 32);
}
