#pragma once
#include <lk/types.h>
#define LK_ENTROPY_SEED_SIZE 64U
/* Hardware-backed provider: 0 success, -1 retryable, -2 unsupported. */
int lk_entropy_word(lk_u64 *value);
/* Bounded retries; clears the whole buffer on failure. No clock/ID fallback. */
int lk_entropy_seed(unsigned char seed[LK_ENTROPY_SEED_SIZE]);
void lk_entropy_clear(unsigned char seed[LK_ENTROPY_SEED_SIZE]);
/* Stateless hardware output, usable concurrently without allocator or locks.
 * Failure clears all requested output. No software PRNG or timer fallback. */
int lk_entropy_fill(void *output, __SIZE_TYPE__ size);
/* Unbiased rejection sampling in [0, bound), with bounded failure. */
int lk_entropy_uniform(lk_u64 bound, lk_u64 *value);
