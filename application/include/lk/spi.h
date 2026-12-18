#pragma once
#include <lk/types.h>
/* Caller serializes an exclusively owned controller. Offsets are controller
 * relative; no physical addresses or board wiring in the protocol engine. */
struct lk_spi {
    void *context;
    lk_u32 (*read)(void *,lk_u32);
    void (*write)(void *,lk_u32,lk_u32);
    lk_u64 (*time_us)(void *);
    lk_u32 source_hz, speed_hz, timeout_us, pad;
    unsigned failed;
};
int lk_mtk_spi_init(struct lk_spi *);
int lk_mtk_spi_transfer(struct lk_spi *,const unsigned char *,unsigned char *,lk_u32);
