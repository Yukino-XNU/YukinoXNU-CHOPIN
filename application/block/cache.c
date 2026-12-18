#include <lk/block_cache.h>
#include <lk/memory.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static int bounds(const struct lk_block_cache *c,lk_u64 lba,lk_u32 count)
{return count && lba<c->backing.count && count<=c->backing.count-lba;}

/* Four ways per set retain interleaved metadata/data working sets. Ages are
 * bounded ranks, so eviction stays correct across arbitrarily long uptimes. */
static unsigned select_slot(struct lk_block_cache *c,lk_u64 base)
{
    unsigned first=(unsigned)((base/LK_BLOCK_CACHE_WINDOW)%
        (LK_BLOCK_CACHE_SLOTS/LK_BLOCK_CACHE_WAYS))*LK_BLOCK_CACHE_WAYS;
    unsigned victim=first,old=LK_BLOCK_CACHE_WAYS;
    for(unsigned i=first;i<first+LK_BLOCK_CACHE_WAYS;++i){
        if(c->slot[i].valid && c->slot[i].base==base){victim=i;old=c->slot[i].age;goto touch;}
        if(c->slot[i].age>c->slot[victim].age)victim=i;
    }
    for(unsigned i=first;i<first+LK_BLOCK_CACHE_WAYS;++i)
        if(!c->slot[i].valid){victim=i;break;}
    c->slot[victim].base=base;c->slot[victim].valid=0;
touch:
    for(unsigned i=first;i<first+LK_BLOCK_CACHE_WAYS;++i)
        if(i!=victim && c->slot[i].valid && c->slot[i].age<old)++c->slot[i].age;
    c->slot[victim].age=0;return victim;
}

static int cached_read(void *context,lk_u64 lba,lk_u32 count,void *out)
{
    struct lk_block_cache *c=context;
    if(!out || !bounds(c,lba,count))return LK_BLOCK_INVALID;
    lk_u64 next=lba+count;
    int sequential=c->sequential && c->next==lba;
    c->sequential=0;
    /* Large I/O already amortizes command overhead; avoid an extra copy. */
    if(count>=LK_BLOCK_CACHE_WINDOW){
        int error=c->backing.read(c->backing.context,lba,count,out);
        if(!error){c->next=next;c->sequential=1;}
        return error;
    }
    unsigned char *p=out;
    while(count){
        unsigned skip=lba%LK_BLOCK_CACHE_WINDOW;
        lk_u64 base=lba-skip;
        unsigned index=select_slot(c,base);
        lk_u32 n=LK_BLOCK_CACHE_WINDOW-skip;if(n>count)n=count;
        lk_u32 mask=((1U<<n)-1)<<skip;
        unsigned char *slot=c->data+(lk_u64)index*LK_BLOCK_CACHE_WINDOW*c->backing.size;
        if((c->slot[index].valid&mask)!=mask){
            lk_u32 fetch=sequential ? LK_BLOCK_CACHE_WINDOW-skip:n;
            if(fetch>c->backing.count-lba)fetch=(lk_u32)(c->backing.count-lba);
            /* Mark invalid before DMA: even a failed transfer may write bytes. */
            lk_u32 touched=((1U<<fetch)-1)<<skip;c->slot[index].valid&=~touched;
            ++c->misses;
            int error=c->backing.read(c->backing.context,lba,fetch,slot+(lk_u64)skip*c->backing.size);
            if(error){
                /* An unreadable speculative neighbour must not fail a readable
                 * requested range. Read commands are idempotent; writes never retry. */
                if(fetch==n || (error=c->backing.read(c->backing.context,lba,n,slot+(lk_u64)skip*c->backing.size)))return error;
                fetch=n;touched=mask;
            }
            c->slot[index].valid|=touched;c->prefetched+=fetch-n;
        }else ++c->hits;
        memcpy(p,slot+(lk_u64)skip*c->backing.size,(lk_u64)n*c->backing.size);
        p+=(lk_u64)n*c->backing.size;lba+=n;count-=n;
    }
    c->next=next;c->sequential=1;return 0;
}

static int cached_write(void *context,lk_u64 lba,lk_u32 count,const void *input)
{
    struct lk_block_cache *c=context;
    if(!input || !bounds(c,lba,count))return LK_BLOCK_INVALID;
    c->sequential=0;
    c->dirty=1; /* Even a failed WRITE may have reached the device cache. */
    lk_u64 end=lba+count;
    for(unsigned i=0;i<LK_BLOCK_CACHE_SLOTS;++i){
        lk_u64 first=c->slot[i].base;
        if(c->slot[i].valid && lba<first+LK_BLOCK_CACHE_WINDOW && first<end){
            unsigned begin=lba>first ? (unsigned)(lba-first):0;
            unsigned finish=end<first+LK_BLOCK_CACHE_WINDOW ? (unsigned)(end-first):LK_BLOCK_CACHE_WINDOW;
            c->slot[i].valid&=~(((1U<<(finish-begin))-1)<<begin);
        }
    }
    int error=c->backing.write(c->backing.context,lba,count,input);
    /* Write-through, never deferred write-back. Keeping a small successful
     * write eliminates the next physical-block read in repeated 512-byte
     * read/modify/write updates. Large writes avoid this additional copy. */
    if(error || count>=LK_BLOCK_CACHE_WINDOW)return error;
    const unsigned char *p=input;
    while(count){
        unsigned skip=lba%LK_BLOCK_CACHE_WINDOW;
        lk_u64 base=lba-skip;lk_u32 n=LK_BLOCK_CACHE_WINDOW-skip;if(n>count)n=count;
        unsigned index=select_slot(c,base);
        unsigned char *slot=c->data+(lk_u64)(index*LK_BLOCK_CACHE_WINDOW+skip)*c->backing.size;
        memcpy(slot,p,(lk_u64)n*c->backing.size);
        c->slot[index].valid|=((1U<<n)-1)<<skip;
        p+=(lk_u64)n*c->backing.size;lba+=n;count-=n;
    }
    return 0;
}
static int cached_flush(void *context)
{
    struct lk_block_cache *c=context;
    if(!c->dirty)return 0;
    int error=c->backing.flush(c->backing.context);
    if(!error)c->dirty=0;
    return error;
}
int lk_block_cache_open(struct lk_block_cache *c,struct lk_block *disk,void *memory,lk_u32 bytes)
{
    if(!c || !disk || !disk->read || !disk->count ||
       disk->size<512 || disk->size>4096 || (disk->size&(disk->size-1)) ||
       disk->count>~(lk_u64)0/disk->size || !memory ||
       bytes<LK_BLOCK_CACHE_SLOTS*LK_BLOCK_CACHE_WINDOW*disk->size)return LK_BLOCK_INVALID;
    memset(c,0,sizeof(*c));c->backing=*disk;c->data=memory;
    c->dirty=1; /* First flush must also drain any inherited device state. */
    disk->context=c;disk->read=cached_read;
    disk->write=c->backing.write ? cached_write:0;
    disk->flush=c->backing.flush ? cached_flush:0;
    return 0;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
