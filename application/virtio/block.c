/* Modern virtio-MMIO / split ring. One bounded synchronous request at a time.
 * The caller serializes I/O and retains DMA memory after any timeout. */
#include <lk/virtio_block.h>
#include <lk/memory.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

typedef unsigned short u16;
struct desc { lk_u64 address; lk_u32 length; u16 flags, next; };
struct avail { u16 flags; volatile u16 index; u16 ring[8]; };
struct used_entry { lk_u32 id, length; };
struct used { u16 flags; volatile u16 index; struct used_entry ring[8]; };
struct request { lk_u32 type, reserved; lk_u64 sector; };
_Static_assert(sizeof(struct desc)==16 && sizeof(struct request)==16,"virtio wire layout");
#define DATA 0x4000U
#define MAX_IO 0x100000U
static lk_u32 rd(struct lk_virtio_block *v, lk_u32 r) { return v->io.read32(v->io.context,r); }
static void wr(struct lk_virtio_block *v, lk_u32 r, lk_u32 n) { v->io.write32(v->io.context,r,n); }
static void sync(struct lk_virtio_block *v, lk_u32 off, lk_u32 len, int cpu)
{ v->io.sync(v->io.context,off,len,cpu); }
static int transfer(struct lk_virtio_block *v, lk_u32 type, lk_u64 sector, lk_u32 count, void *data)
{
    if (!v->ready || count>MAX_IO || (type!=4 && (!count || count%512 || !data ||
        sector>v->sectors || count/512>v->sectors-sector))) return LK_BLOCK_INVALID;
    if (type==1 && !v->writable) return LK_BLOCK_READ_ONLY;
    unsigned char *mem=v->io.memory;
    struct desc *d=(void *)mem;
    struct avail *a=(void *)(mem+0x1000);
    struct used *u=(void *)(mem+0x2000);
    struct request *r=(void *)(mem+0x3000);
    volatile unsigned char *status=mem+0x3010;
    *r=(struct request){type,0,sector}; *status=0xff;
    if (type==1) memcpy(mem+DATA,data,count);
    d[0]=(struct desc){v->io.physical+0x3000,16,1,type==4 ? 2 : 1};
    d[1]=(struct desc){v->io.physical+DATA,count,(u16)(1 | (type==0 ? 2:0)),2};
    d[2]=(struct desc){v->io.physical+0x3010,1,2,0};
    a->flags=1; /* suppress device IRQs, including after index wrap */
    a->ring[v->next%8]=0;
    sync(v,0,3*sizeof(*d),0);
    sync(v,0x3000,17,0);
    if(count)sync(v,DATA,count,0);
    a->index=(u16)(v->next+1);
    sync(v,0x1000,sizeof(*a),0);
    wr(v,0x50,0);
    lk_u64 start=v->io.time_us(v->io.context);
    for (;;) {
        sync(v,0x2000,sizeof(*u),1);
        if (u->index!=(u16)v->next) break;
        if (v->io.time_us(v->io.context)-start>=v->timeout_us) {
            v->ready=0; /* Never recycle a buffer still owned by the device. */
            return LK_BLOCK_TIMEOUT;
        }
    }
    sync(v,0x3010,1,1);
    if(type==0)sync(v,DATA,count,1);
    struct used_entry done=u->ring[v->next%8];
    if (u->index!=(u16)(v->next+1) || done.id || done.length!=(type==0 ? count+1:1)) {
        v->ready=0; return LK_BLOCK_IO;
    }
    ++v->next;
    lk_u32 irq=rd(v,0x60); if (irq) wr(v,0x64,irq);
    if (*status) return *status==2 ? LK_BLOCK_UNSUPPORTED : LK_BLOCK_IO;
    if (type==0) memcpy(data,mem+DATA,count);
    return 0;
}
static int read_blocks(void *context, lk_u64 lba, lk_u32 count, void *buffer)
{
    struct lk_virtio_block *v=context;
    if (!count || lba>v->sectors || count>v->sectors-lba) return LK_BLOCK_INVALID;
    unsigned char *p=buffer;
    while (count) {
        lk_u32 n=count>MAX_IO/512 ? MAX_IO/512:count;
        int error=transfer(v,0,lba,n*512,p); if (error) return error;
        lba+=n; count-=n; p+=n*512;
    }
    return 0;
}
static int write_blocks(void *context, lk_u64 lba, lk_u32 count, const void *buffer)
{
    struct lk_virtio_block *v=context;
    if (!count || lba>v->sectors || count>v->sectors-lba) return LK_BLOCK_INVALID;
    const unsigned char *p=buffer;
    while (count) {
        lk_u32 n=count>MAX_IO/512 ? MAX_IO/512:count;
        int error=transfer(v,1,lba,n*512,(void *)(lk_uptr)p); if (error) return error;
        lba+=n; count-=n; p+=n*512;
    }
    return 0;
}
static int flush(void *context)
{
    struct lk_virtio_block *v=context;
    return v->flush_supported ? transfer(v,4,0,0,0) : LK_BLOCK_UNSUPPORTED;
}
int lk_virtio_block_open(struct lk_virtio_block *v, const struct lk_dma_io *io, struct lk_block *disk)
{
    if (!v || !disk) return LK_BLOCK_INVALID;
    memset(v,0,sizeof(*v)); memset(disk,0,sizeof(*disk));
    if (!io || !io->memory || !io->read32 || !io->write32 || !io->time_us || !io->sync ||
        io->bytes<LK_VIRTIO_DMA_BYTES || (io->physical & 4095) ||
        io->physical>~(lk_u64)0-io->bytes) return LK_BLOCK_INVALID;
    v->io=*io; v->timeout_us=5000000;
    if (rd(v,0)!=0x74726976 || rd(v,4)!=2 || rd(v,8)!=2) return LK_BLOCK_UNSUPPORTED;
    /* A live queue belongs to an earlier owner. Do not reset somebody's DMA. */
    if (rd(v,0x70)) return LK_BLOCK_BUSY;
    wr(v,0x70,1); wr(v,0x70,3);
    wr(v,0x14,1); if (!(rd(v,0x10)&1)) return LK_BLOCK_UNSUPPORTED;
    wr(v,0x14,0); lk_u32 features=rd(v,0x10);
    v->writable=!(features&(1U<<5)); v->flush_supported=!!(features&(1U<<9));
    wr(v,0x24,0); wr(v,0x20,features&((1U<<5)|(1U<<9)));
    wr(v,0x24,1); wr(v,0x20,1);
    wr(v,0x70,11); if (!(rd(v,0x70)&8)) return LK_BLOCK_UNSUPPORTED;
    wr(v,0x30,0);
    if (rd(v,0x44) || rd(v,0x34)<8) return LK_BLOCK_UNSUPPORTED;
    memset(io->memory,0,LK_VIRTIO_DMA_BYTES);
    sync(v,0,LK_VIRTIO_DMA_BYTES,0);
    wr(v,0x38,8);
    wr(v,0x80,(lk_u32)io->physical); wr(v,0x84,io->physical>>32);
    wr(v,0x90,(lk_u32)(io->physical+0x1000)); wr(v,0x94,(io->physical+0x1000)>>32);
    wr(v,0xa0,(lk_u32)(io->physical+0x2000)); wr(v,0xa4,(io->physical+0x2000)>>32);
    wr(v,0x44,1); wr(v,0x70,15);
    for (unsigned retry=0;retry<8;++retry) {
        lk_u32 gen=rd(v,0xfc), lo=rd(v,0x100), hi=rd(v,0x104);
        if (rd(v,0xfc)==gen) { v->sectors=(lk_u64)hi<<32 | lo; break; }
    }
    if (!v->sectors || v->sectors>~(lk_u64)0/512) return LK_BLOCK_IO;
    v->ready=1;
    *disk=(struct lk_block){v,v->sectors,512,read_blocks,v->writable ? write_blocks:0,flush};
    return 0;
}
#if defined(__clang__)
#pragma clang attribute pop
#endif
