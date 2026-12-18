#include <lk/xnu_pmif.h>
#include <lk/pmif.h>
#include <IOKit/IOLocks.h>
extern unsigned long ml_io_map(unsigned long,unsigned long);
static IOLock *guard;
static lk_uptr mapped;
static lk_u64 physical;
static struct lk_pmif bus;

static lk_u64 ticks(void *context)
{
    (void)context;lk_u64 t,h;
    __asm__ volatile("mrs %0,cntpct_el0":"=r"(t));
    __asm__ volatile("mrs %0,cntfrq_el0":"=r"(h));
    return h ? (t/h)*1000000+(t%h)*1000000/h:0;
}
static int read32(void *context,lk_u32 offset,lk_u32 *value)
{
    (void)context;
    if(offset>=0x900 || (offset&3))return -1;
    *value=*(volatile lk_u32 *)(mapped+offset);return 0;
}
static int write32(void *context,lk_u32 offset,lk_u32 value)
{
    (void)context;
    if(offset!=0x880 && offset!=0x884 && offset!=0x8a4)return -1;
    if((offset==0x884 && value>255) || (offset==0x8a4 && value!=1))return -1;
    if(offset==0x880 && ((value&0xc0000000U)!=0xc0000000U || (value&0x10ff0000U)))return -1;
    __asm__ volatile("dmb oshst":::"memory");
    *(volatile lk_u32 *)(mapped+offset)=value;
    __asm__ volatile("dsb osh":::"memory");return 0;
}
int yukino_pmif_open(lk_u64 base,lk_u64 size)
{
    if(base<0x10000000 || base>0xfffff000 || (base&4095) || size!=4096)return -1;
    IOLock *lock=__atomic_load_n(&guard,__ATOMIC_ACQUIRE);
    if(!lock){
        IOLock *next=IOLockAlloc();
        if(!next)return -1;
        IOLock *expected=0;
        if(!__atomic_compare_exchange_n(&guard,&expected,next,0,__ATOMIC_RELEASE,__ATOMIC_ACQUIRE))IOLockFree(next);
        lock=__atomic_load_n(&guard,__ATOMIC_ACQUIRE);
    }
    IOLockLock(lock);
    int status=-1;
    if(!mapped){
        mapped=ml_io_map(base,size);physical=base;
        if(mapped){
            lk_u32 init,issue;
            bus=(struct lk_pmif){.read32=read32,.write32=write32,.ticks=ticks,.timeout=5000,.channel=0x880};
            if(read32(0,0,&init) || read32(0,0x3b8,&issue) || !(init&1) || !(issue&1))bus.failed=1;
        }
    }
    if(mapped && physical==base && !bus.failed)status=0;
    IOLockUnlock(lock);return status;
}
int yukino_pmif_read(unsigned slave,unsigned address,unsigned char *value)
{
    IOLock *lock=__atomic_load_n(&guard,__ATOMIC_ACQUIRE);
    if(!lock)return -1;
    IOLockLock(lock);
    int status=mapped ? lk_pmif_read8(&bus,slave,address,value):-1;
    IOLockUnlock(lock);return status;
}
int yukino_pmif_update(unsigned slave,unsigned address,unsigned mask,unsigned value)
{
    IOLock *lock=__atomic_load_n(&guard,__ATOMIC_ACQUIRE);
    if(!lock || mask>255 || value>255)return -1;
    IOLockLock(lock);
    unsigned char old,verify;int status=-1;
    if(mapped && !lk_pmif_read8(&bus,slave,address,&old)){
        unsigned char next=(unsigned char)((old&~mask)|(value&mask));
        if((next==old || !lk_pmif_write8(&bus,slave,address,next)) &&
           !lk_pmif_read8(&bus,slave,address,&verify) && (verify&mask)==(next&mask))status=0;
    }
    IOLockUnlock(lock);return status;
}
