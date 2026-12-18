#pragma once
#include <lk/types.h>
/* Native clients share one serialized PMIF software channel. No reset or
 * permission programming; a timed-out transaction poisons the channel. */
int yukino_pmif_open(lk_u64 base, lk_u64 size);
int yukino_pmif_read(unsigned slave, unsigned address, unsigned char *value);
int yukino_pmif_update(unsigned slave, unsigned address, unsigned mask, unsigned value);
