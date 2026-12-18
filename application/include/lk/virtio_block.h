#pragma once
#include <lk/block.h>
#define LK_VIRTIO_DMA_BYTES (0x4000U+0x100000U)
struct lk_virtio_block {
    struct lk_dma_io io;
    lk_u64 sectors;
    lk_u32 timeout_us;
    unsigned short next;
    int writable, flush_supported, ready;
};
int lk_virtio_block_open(struct lk_virtio_block *, const struct lk_dma_io *, struct lk_block *);
