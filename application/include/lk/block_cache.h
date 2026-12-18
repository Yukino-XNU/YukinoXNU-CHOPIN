#pragma once
#include <lk/block.h>

#define LK_BLOCK_CACHE_WAYS 4U
#define LK_BLOCK_CACHE_SLOTS 64U
#define LK_BLOCK_CACHE_WINDOW 16U
#define LK_BLOCK_CACHE_BYTES (LK_BLOCK_CACHE_SLOTS*LK_BLOCK_CACHE_WINDOW*4096U)
struct lk_block_cache {
    struct lk_block backing;
    unsigned char *data;
    struct { lk_u64 base; lk_u32 valid,age; } slot[LK_BLOCK_CACHE_SLOTS];
    lk_u64 next, hits, misses, prefetched;
    int sequential, dirty;
};
/* Read cache only: writes stay synchronous and invalidate before dispatch,
 * including failed/ambiguous completions. Caller serializes all callbacks.
 * Speculative reads start only after a sequential access is observed. */
int lk_block_cache_open(struct lk_block_cache *,struct lk_block *,void *,lk_u32);
