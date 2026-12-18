#include <lk/block_queue.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct lk_block_request request(unsigned id,unsigned op,lk_u64 offset,unsigned bytes)
{return (struct lk_block_request){offset,bytes,op,(void *)(lk_uptr)(id+1)};}
int main(void)
{
    struct lk_block_queue q={0};struct lk_block_request out[LK_BLOCK_QUEUE_BATCH];
    /* Exact FIFO ordering through thousands of wraps. A flush and a change
     * of direction may never be merged away or moved across a write. */
    unsigned seed=1,submitted=0,completed=0,fences=0;
    struct lk_block_request oracle[6000];
    for(unsigned i=0;i<6000;++i){
        seed=seed*1664525U+1013904223U;
        unsigned op=i%17==16 ? LK_BLOCK_FLUSH:(seed>>31);
        oracle[i]=request(i,op,(lk_u64)i*4096,op==LK_BLOCK_FLUSH ? 0:4096);
        while(lk_block_queue_push(&q,&oracle[i])==1){
            unsigned n=lk_block_queue_take(&q,out,16);assert(n);
            for(unsigned j=0;j<n;++j){assert(!memcmp(&out[j],&oracle[completed++],sizeof(out[j])));
                if(out[j].operation==LK_BLOCK_FLUSH){assert(n==1);++fences;}}
        }
        ++submitted;
    }
    while(q.count){unsigned n=lk_block_queue_take(&q,out,16);assert(n);
        for(unsigned j=0;j<n;++j){assert(!memcmp(&out[j],&oracle[completed++],sizeof(out[j])));
            if(out[j].operation==LK_BLOCK_FLUSH){assert(n==1);++fences;}}}
    assert(completed==submitted && fences==6000/17);
    /* Independent command-count comparison for queued sequential 4K I/O:
     * depth128 becomes eight 64K transfers; no added coalescing delay. */
    unsigned commands=0;
    for(unsigned i=0;i<128;++i){struct lk_block_request r=request(i,LK_BLOCK_READ,i*4096,4096);assert(!lk_block_queue_push(&q,&r));}
    struct lk_block_request overflow=request(128,LK_BLOCK_READ,0,1);assert(lk_block_queue_push(&q,&overflow)==1);
    while(q.count){assert(lk_block_queue_take(&q,out,16)==16);++commands;}assert(commands==8);
    struct lk_block_request a=request(0,LK_BLOCK_WRITE,0,0x90000),b=request(1,LK_BLOCK_WRITE,0x90000,0x90000);
    assert(!lk_block_queue_push(&q,&a) && !lk_block_queue_push(&q,&b));
    assert(lk_block_queue_take(&q,out,16)==1 && lk_block_queue_take(&q,out,16)==1);
    a=request(0,LK_BLOCK_READ,~(lk_u64)0,4096);assert(lk_block_queue_push(&q,&a)<0);
    a=request(0,LK_BLOCK_FLUSH,0,4096);assert(lk_block_queue_push(&q,&a)<0);
    a=request(0,LK_BLOCK_READ,0,0);assert(lk_block_queue_push(&q,&a)<0);
    a=request(0,LK_BLOCK_WRITE,0,0x100001);assert(lk_block_queue_push(&q,&a)<0);
    assert(!q.count && !lk_block_queue_take(&q,out,16));
    puts("Block FIFO: 6000 requests/order/fences/wrap/bounds PASS; queued 128x4K -> 8 commands (model, no hardware speed claim)");
}
