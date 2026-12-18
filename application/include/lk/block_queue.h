#pragma once
#include <lk/types.h>
#define LK_BLOCK_QUEUE_DEPTH 128U
#define LK_BLOCK_QUEUE_BATCH 16U
#define LK_BLOCK_QUEUE_BYTES 0x100000U
enum lk_block_operation {LK_BLOCK_READ,LK_BLOCK_WRITE,LK_BLOCK_FLUSH};
struct lk_block_request {lk_u64 offset;lk_u32 bytes,operation;void *token;};
struct lk_block_queue {
    struct lk_block_request requests[LK_BLOCK_QUEUE_DEPTH];
    unsigned head,count;
};
/* Caller serializes operations. No waiting, allocation, reordering or timers.
 * FLUSH is an unmergeable FIFO fence; only already queued neighbours merge. */
int lk_block_queue_push(struct lk_block_queue *,const struct lk_block_request *);
unsigned lk_block_queue_take(struct lk_block_queue *,struct lk_block_request *,unsigned);
