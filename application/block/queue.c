#include <lk/block_queue.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
int lk_block_queue_push(struct lk_block_queue *q,const struct lk_block_request *r)
{
    if(!q || !r || !r->token || r->operation>LK_BLOCK_FLUSH ||
       (r->operation==LK_BLOCK_FLUSH ? r->bytes!=0:!r->bytes) ||
       r->bytes>LK_BLOCK_QUEUE_BYTES || r->offset>~(lk_u64)0-r->bytes)return -1;
    if(q->count==LK_BLOCK_QUEUE_DEPTH)return 1;
    q->requests[(q->head+q->count)%LK_BLOCK_QUEUE_DEPTH]=*r;++q->count;return 0;
}
unsigned lk_block_queue_take(struct lk_block_queue *q,struct lk_block_request *out,unsigned capacity)
{
    if(!q || !out || !capacity || !q->count)return 0;
    if(capacity>LK_BLOCK_QUEUE_BATCH)capacity=LK_BLOCK_QUEUE_BATCH;
    unsigned count=0,total=0;lk_u64 next=0;unsigned op=q->requests[q->head].operation;
    while(count<capacity && q->count){
        struct lk_block_request *r=&q->requests[q->head];
        if(count && (op==LK_BLOCK_FLUSH || r->operation!=op || r->offset!=next ||
                     r->bytes>LK_BLOCK_QUEUE_BYTES-total))break;
        out[count++]=*r;total+=r->bytes;next=r->offset+r->bytes;
        *r=(struct lk_block_request){0};q->head=(q->head+1)%LK_BLOCK_QUEUE_DEPTH;--q->count;
    }
    return count;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
