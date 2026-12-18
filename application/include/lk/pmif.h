#pragma once
#include <lk/types.h>

/* SPMI client using an initialized PMIF SW channel. No bus reset,
 * clock/permission changes or draining another client's data. Read-only
 * clients reject write commands in their write32 callback. */
struct lk_pmif {
    void *context;
    int (*read32)(void *, lk_u32 offset, lk_u32 *value);
    int (*write32)(void *, lk_u32 offset, lk_u32 value);
    lk_u64 (*ticks)(void *);
    lk_u64 timeout;
    lk_u32 channel, stage, status;
    int failed;
};
int lk_pmif_read8(struct lk_pmif *bus, lk_u32 slave, lk_u32 address, unsigned char *value);
/* Explicit writable clients must separately restrict allowed PMIC addresses. */
int lk_pmif_write8(struct lk_pmif *bus, lk_u32 slave, lk_u32 address, unsigned char value);
