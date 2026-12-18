#pragma once

#include <lk/types.h>

#define LK_MEMORY_MAX_BANKS 32
#define LK_MEMORY_MAX_RESERVED 128
#define LK_MEMORY_MAX_USABLE (LK_MEMORY_MAX_BANKS + LK_MEMORY_MAX_RESERVED)

struct lk_memory_range {
    lk_u64 base;
    lk_u64 size;
};

/* Non-empty, non-wrapping intervals, with no physical memory access. */
static inline int lk_memory_range_contains(const struct lk_memory_range *outer,
                                           const struct lk_memory_range *inner)
{
    return outer && inner && outer->size && inner->size &&
           outer->size <= ~(lk_u64)0 - outer->base &&
           inner->size <= ~(lk_u64)0 - inner->base &&
           inner->base >= outer->base && inner->size <= outer->size &&
           inner->base - outer->base <= outer->size - inner->size;
}

struct lk_memory_map {
    struct lk_memory_range banks[LK_MEMORY_MAX_BANKS];
    struct lk_memory_range reserved[LK_MEMORY_MAX_RESERVED];
    struct lk_memory_range usable[LK_MEMORY_MAX_USABLE];
    lk_u32 bank_count, reserved_count, usable_count, dynamic_count;
    lk_u64 total_ram, total_usable;
};

/* Generic interval operations; device policy supplies RAM and excluded ranges. */
int lk_memory_add_range(struct lk_memory_range *ranges, lk_u32 *count, lk_u32 capacity,
                         lk_u64 base, lk_u64 size);
/* On error usable_count is zero; no physical memory is touched. */
int lk_memory_finalize(struct lk_memory_map *map);

/* Select an aligned candidate inside [minimum, maximum), without allocating it. */
int lk_memory_find(const struct lk_memory_map *map, lk_u64 size, lk_u64 alignment,
                   lk_u64 minimum, lk_u64 maximum, lk_u64 *base);

/* Claim a non-empty interval contained in one usable range. Updates exclusions
 * and usable accounting atomically; failure leaves the entire map unchanged.
 * This does not map or write physical RAM. No release/reuse during boot.
 */
int lk_memory_claim(struct lk_memory_map *map, struct lk_memory_range range);
