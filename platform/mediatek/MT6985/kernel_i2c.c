/* MT6985 AP I2C v2, short PIO transfers. Clock gates and pin modes match
 * Xiaomi corot-t-oss clk-mt6985-peri.c and pinctrl-mtk-mt6985.h. */
#include <lk/xnu_power.h>
#include <IOKit/IOLocks.h>
extern unsigned long ml_io_map(unsigned long,unsigned long);
static struct native_bus {
    lk_uptr registers;
    struct lk_mtk_i2c chip;
    IOLock *lock;
} buses[3];
static lk_uptr gpio;
static lk_u64 usec(void *context)
{(void)context;lk_u64 t,h;__asm__ volatile("mrs %0,cntpct_el0":"=r"(t));__asm__ volatile("mrs %0,cntfrq_el0":"=r"(h));return h ? t/h*1000000+t%h*1000000/h:0;}
static lk_u16 read16(void *context,unsigned offset)
{return *(volatile lk_u16 *)(((struct native_bus *)context)->registers+offset);}
static void write16(void *context,unsigned offset,lk_u16 value)
{__asm__ volatile("dmb oshst":::"memory");*(volatile lk_u16 *)(((struct native_bus *)context)->registers+offset)=value;__asm__ volatile("dsb osh":::"memory");}
static unsigned char read8(void *context,unsigned offset)
{return *(volatile unsigned char *)(((struct native_bus *)context)->registers+offset);}
static void write8(void *context,unsigned offset,unsigned char value)
{__asm__ volatile("dmb oshst":::"memory");*(volatile unsigned char *)(((struct native_bus *)context)->registers+offset)=value;__asm__ volatile("dsb osh":::"memory");}
static void mode(unsigned pin,unsigned function)
{
    volatile lk_u32 *reg=(volatile lk_u32 *)(gpio+0x300+(pin/8)*16);
    unsigned shift=(pin%8)*4;lk_u32 old=*reg;
    *reg=(old&~(15U<<shift))|(function<<shift);__asm__ volatile("dsb osh":::"memory");
}
static int transfer(void *context,unsigned address,const unsigned char *tx,unsigned nt,unsigned char *rx,unsigned nr)
{
    struct native_bus *b=context;IOLockLock(b->lock);
    int error=lk_mtk_i2c_transfer(&b->chip,address,tx,nt,rx,nr);
    IOLockUnlock(b->lock);return error;
}
int yukino_i2c_open(unsigned slot,lk_u64 base,lk_u64 clock,unsigned gate,
    unsigned scl,unsigned sda,unsigned function,struct lk_power_bus *out)
{
    if(slot>=3 || !out || base<0x11000000 || base>0x11ffffff || (base&4095) ||
       clock<0x11000000 || clock>0x11ffffff || (clock&4095) || gate>31 ||
       scl>240 || sda>240 || function>7)return -1;
    struct native_bus *b=&buses[slot];
    /* One serialized startup owner, no published client until open completes. */
    if(b->lock)return -1;
    b->lock=IOLockAlloc();if(!b->lock)return -1;
    lk_uptr cg=ml_io_map(clock,4096);b->registers=ml_io_map(base,4096);
    if(!gpio)gpio=ml_io_map(0x10005000,4096);
    if(!cg || !b->registers || !gpio)return -1;
    *(volatile lk_u32 *)(cg+0xe04)=1U<<gate;__asm__ volatile("dsb osh":::"memory");
    if(*(volatile lk_u32 *)(cg+0xe00)&(1U<<gate))return -1;
    mode(scl,function);mode(sda,function);
    /* Boot firmware already uses these gauge/charger buses. Keep its actual
     * source divider and timing; do not assume a PLL rate or reset a live bus. */
    if(!read16(b,0x20) || (read16(b,0x24)&1))return -1;
    b->chip=(struct lk_mtk_i2c){.context=b,.read16=read16,.write16=write16,.read8=read8,.write8=write8,.time_us=usec};
    *out=(struct lk_power_bus){.context=b,.transfer=transfer};return 0;
}
