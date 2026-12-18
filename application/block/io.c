#include <lk/block.h>
#include <lk/memory.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

int lk_block_read_bytes(const struct lk_block *d, lk_u64 offset, lk_u32 count,
                        void *output, void *scratch, lk_u32 scratch_size)
{
    if (!d || !d->read || !d->size || d->size > 65536 || (d->size & (d->size-1)) ||
        d->count > ~(lk_u64)0/d->size || !output || !scratch || scratch_size < d->size)
        return LK_BLOCK_INVALID;
    lk_u64 capacity = d->count*d->size;
    if (offset > capacity || count > capacity-offset) return LK_BLOCK_INVALID;
    unsigned char *p = output;
    while (count) {
        lk_u32 skip = offset % d->size;
        if (!skip && count>=d->size) {
            lk_u32 blocks=count/d->size, length=blocks*d->size;
            int error=d->read(d->context,offset/d->size,blocks,p);
            if (error) return error;
            p+=length; offset+=length; count-=length;
            continue;
        }
        lk_u32 n = d->size-skip;
        if (n > count) n = count;
        int error = d->read(d->context, offset/d->size, 1, scratch);
        if (error) return error;
        memcpy(p, (unsigned char *)scratch+skip, n);
        p += n; count -= n; offset += n;
    }
    return 0;
}

int lk_block_write_bytes(const struct lk_block *d,lk_u64 offset,lk_u32 count,
                          const void *input,void *scratch,lk_u32 bytes)
{
    if(!d || !d->write)return LK_BLOCK_READ_ONLY;
    if(!d->read || !d->size || d->size>65536 || (d->size&(d->size-1)) ||
       d->count>~(lk_u64)0/d->size || !input || !scratch || bytes<d->size)
        return LK_BLOCK_INVALID;
    lk_u64 capacity=d->count*d->size;
    if(offset>capacity || count>capacity-offset)return LK_BLOCK_INVALID;
    const unsigned char *data=input;
    while(count){
        lk_u32 skip=(lk_u32)(offset%d->size);
        if(!skip && count>=d->size){
            lk_u32 blocks=count/d->size,length=blocks*d->size;
            int error=d->write(d->context,offset/d->size,blocks,data);if(error)return error;
            offset+=length;data+=length;count-=length;continue;
        }
        lk_u32 n=d->size-skip;if(n>count)n=count;
        int error=d->read(d->context,offset/d->size,1,scratch);if(error)return error;
        memcpy((unsigned char *)scratch+skip,data,n);
        error=d->write(d->context,offset/d->size,1,scratch);if(error)return error;
        offset+=n;data+=n;count-=n;
    }
    return 0;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
