/* corot native touch adapter. GPIOs, supplies and bus resources arrive in ADT.
 * Register sequences follow pinned Xiaomi corot-t-oss SPI, pinctrl, clock,
 * MT6373 regulator and PMIF sources; no controller firmware programming. */
#include <lk/xnu_touch.h>
#include <lk/spi.h>
#include <lk/xnu_pmif.h>
#include <libkern/libkern.h>
#include <pexpert/device_tree.h>
extern unsigned long ml_io_map(unsigned long,unsigned long);
static struct {
    lk_uptr spi,gpio,irq_io,spi_io,clock,mux;
    lk_u32 pins[6],rails[7],bounds[2];
    struct lk_spi controller;
    struct lk_goodix chip;
    lk_u64 esd_time, poll_time;
    unsigned stage, packets, errors, fallback;
} touch;
static struct lk_touch_diagnostics diagnostic;
#define RECORD(field,value) __atomic_store_n(&diagnostic.field,(value),__ATOMIC_RELAXED)
static lk_u32 rd(lk_uptr base,lk_u32 offset){return *(volatile lk_u32 *)(base+offset);}
static void wr(lk_uptr base,lk_u32 offset,lk_u32 value)
{__asm__ volatile("dmb oshst":::"memory");*(volatile lk_u32 *)(base+offset)=value;__asm__ volatile("dsb osh":::"memory");}
static void bits(lk_uptr base,lk_u32 offset,lk_u32 mask,lk_u32 value)
{wr(base,offset,(rd(base,offset)&~mask)|(value&mask));}
static lk_u64 time_us(void *context)
{(void)context;lk_u64 t,h;__asm__ volatile("mrs %0,cntpct_el0":"=r"(t));__asm__ volatile("mrs %0,cntfrq_el0":"=r"(h));return h ? (t/h)*1000000+(t%h)*1000000/h:0;}
static lk_u32 spi_read(void *context,lk_u32 offset){(void)context;return rd(touch.spi,offset);}
static void spi_write(void *context,lk_u32 offset,lk_u32 value){(void)context;wr(touch.spi,offset,value);}
static int transfer(void *context,const unsigned char *tx,unsigned char *rx,lk_u32 size)
{(void)context;return lk_mtk_spi_transfer(&touch.controller,tx,rx,size);}
static int pm_update(lk_u32 addr,unsigned mask,unsigned value)
{
    if(addr!=touch.rails[1] && addr!=touch.rails[2] && addr!=touch.rails[4] && addr!=touch.rails[5])return -1;
    return yukino_pmif_update(touch.rails[0],addr,mask,value);
}
static int pm_open(DTEntry node)
{
    const void *p;unsigned n;lk_u64 pair[2];
    if(SecureDTGetProperty(node,"pmif-reg",&p,&n)!=kSuccess || n!=16)return -1;
    memcpy(pair,p,16);
    if(pair[0]!=0x1c804000 || pair[1]!=4096)return -1;
    return yukino_pmif_open(pair[0],pair[1]);
}
static int map_reg(DTEntry node,const char *name,lk_uptr *out)
{
    const void *p;unsigned n;lk_u64 pair[2];
    if(SecureDTGetProperty(node,name,&p,&n)!=kSuccess || n!=16)return -1;
    memcpy(pair,p,16);
    if(pair[0]>0xffffffff || pair[0]<0x10000000 || pair[1]<0x100 || pair[1]>0x1000 || (pair[0]&4095))return -1;
    *out=ml_io_map(pair[0],pair[1]);return *out ? 0:-1;
}
static int property(DTEntry node,const char *name,void *out,unsigned size)
{const void *p;unsigned n;if(SecureDTGetProperty(node,name,&p,&n)!=kSuccess || n!=size)return -1;memcpy(out,p,size);return 0;}
static void mode(unsigned pin,unsigned function)
{unsigned shift=(pin%8)*4;bits(touch.gpio,0x300+(pin/8)*16,15U<<shift,function<<shift);}
static void reset_pin(int high)
{
    unsigned pin=touch.pins[0],bit=1U<<(pin%32);
    wr(touch.gpio,0x100+(pin/32)*16+(high ? 4:8),bit);
    wr(touch.gpio,(pin/32)*16+4,bit);
}
int yukino_touch_open(void (*delay)(unsigned))
{
    DTEntry node;const void *kind;unsigned length;
    if(!delay || SecureDTLookupEntry(NULL,"/yukino-touch",&node)!=kSuccess)return 0;
    if(SecureDTGetProperty(node,"compatible",&kind,&length)!=kSuccess ||
       length!=sizeof("mediatek,mt6985-goodix-spi") || memcmp(kind,"mediatek,mt6985-goodix-spi",length))return 0;
    touch.stage=1;
    if(map_reg(node,"reg",&touch.spi) || map_reg(node,"gpio-reg",&touch.gpio) ||
       map_reg(node,"irq-iocfg",&touch.irq_io) || map_reg(node,"spi-iocfg",&touch.spi_io) ||
       map_reg(node,"clock-reg",&touch.clock) || map_reg(node,"mux-reg",&touch.mux) ||
       pm_open(node) || property(node,"pins",touch.pins,sizeof(touch.pins)) ||
       property(node,"rails",touch.rails,sizeof(touch.rails)) || property(node,"raw-bounds",touch.bounds,sizeof(touch.bounds)))goto failed;
    /* This transport implements the published SPI6_B pin group and MT6373
     * supply registers. Refuse a different board's wiring before any write. */
    if(touch.pins[0]!=3 || touch.pins[1]!=8 || touch.pins[2]!=164 || touch.pins[3]!=165 ||
       touch.pins[4]!=166 || touch.pins[5]!=167 || touch.rails[0]!=5 ||
       touch.rails[1]!=0x1d23 || touch.rails[2]!=0x1e35 || touch.rails[3]!=4 ||
       touch.rails[4]!=0x1c23 || touch.rails[5]!=0x1e19 || touch.rails[6]!=13 ||
       touch.bounds[0]>65535 || touch.bounds[1]>65535 || !touch.bounds[0] || !touch.bounds[1])goto failed;
    touch.stage=2;
    unsigned char id;
    if(yukino_pmif_read(touch.rails[0],0xb,&id) || id!=0x73)goto failed;
    touch.stage=3;
    mode(touch.pins[0],0);reset_pin(0);mode(touch.pins[1],0);
    wr(touch.gpio,8,1U<<touch.pins[1]); /* interrupt input */
    wr(touch.irq_io,0x64,1U<<10);wr(touch.irq_io,0xc4,1U<<6);
    wr(touch.irq_io,0x78,1U<<10);wr(touch.irq_io,0x88,1U<<10);
    if(pm_update(touch.rails[2],15,touch.rails[3]) || pm_update(touch.rails[1],3,1))goto failed;
    delay(3);
    if(pm_update(touch.rails[5],15,touch.rails[6]) || pm_update(touch.rails[4],3,1))goto failed;
    delay(15);
    touch.stage=4;
    /* Fixed 26 MHz source avoids assumptions about inherited PLL rate. */
    wr(touch.mux,0x78,0x8700);wr(touch.mux,4,1U<<25);
    wr(touch.clock,0x28,1U<<18);
    delay(1);
    if((rd(touch.mux,0x70)&0x8700) || (rd(touch.clock,0x10)&(1U<<18)))goto failed;
    for(unsigned i=2;i<6;++i)mode(touch.pins[i],2);
    wr(touch.spi_io,0x44,(1U<<7)|(1U<<8)|(1U<<9)|(1U<<10));
    wr(touch.spi_io,0x94,(1U<<5)|(1U<<6));
    wr(touch.spi_io,0x58,0x780);wr(touch.spi_io,0x68,0x780);
    bits(touch.spi_io,0,0x3f000,0x9000); /* two groups: 4 mA */
    touch.controller=(struct lk_spi){.read=spi_read,.write=spi_write,.time_us=time_us,
        .source_hz=26000000,.speed_hz=6000000,.timeout_us=5000,.pad=1};
    if(lk_mtk_spi_init(&touch.controller))goto failed;
    delay(2);reset_pin(1);delay(100);
    touch.stage=5;
    touch.chip=(struct lk_goodix){.transfer=transfer,.max_x=(lk_u16)touch.bounds[0],.max_y=(lk_u16)touch.bounds[1]};
    if(lk_goodix_open(&touch.chip))goto failed;
    touch.esd_time=time_us(NULL);
    printf("YukinoXNU: Goodix touch PID=%s SPI6 ready raw=%ux%u event=0x%x prefix=%u config=0x%x\n",
        touch.chip.product,touch.bounds[0],touch.bounds[1],touch.chip.event_addr,touch.chip.prefix,touch.chip.config_id);
    RECORD(ready,1);
    return 1;
failed:
    RECORD(ready,-1);RECORD(status,-(int)touch.stage);
    printf("YukinoXNU: touch unavailable stage=%u SPI=0x%x\n",touch.stage,
           touch.stage>=5 ? rd(touch.spi,0x20):0);
    return -1;
}
int yukino_touch_poll(struct lk_touch_frame *frame)
{
    lk_u64 now=time_us(NULL);
    if(now-touch.esd_time>=1500000){
        int error=lk_goodix_feed_esd(&touch.chip);if(error)return error;
        touch.esd_time=now;
    }
    unsigned high=(rd(touch.gpio,0x200)&(1U<<touch.pins[1]))!=0;
    RECORD(irq,high);
    /* IRQ is a latency hint, never the sole proof that no packet exists.
     * The controller's checked ready flag is authoritative. Read at least
     * every 32ms, including when a handoff leaves the interrupt pad high. */
    if(high && now-touch.poll_time<32000)return 0;
    touch.poll_time=now;
    __atomic_add_fetch(&diagnostic.polls,1,__ATOMIC_RELAXED);
    int status=lk_goodix_poll(&touch.chip,frame);
    if(touch.chip.header[0]){
        __atomic_add_fetch(&diagnostic.packets,1,__ATOMIC_RELAXED);
        const unsigned char *h=touch.chip.header,*p=touch.chip.point;
        RECORD(flags,h[0]);RECORD(point,p[0]);RECORD(request,touch.chip.request);
        RECORD(x,p[2]|((unsigned)p[3]<<8));RECORD(y,p[4]|((unsigned)p[5]<<8));
    }
    if(status==1)__atomic_add_fetch(&diagnostic.frames,1,__ATOMIC_RELAXED);
    if(status<0)__atomic_add_fetch(&diagnostic.rejected,1,__ATOMIC_RELAXED);
    if(status)RECORD(status,status);
    if(touch.chip.header[0] && touch.packets<3){
        ++touch.packets;
        const unsigned char *h=touch.chip.header,*p=touch.chip.point;
        printf("YukinoXNU: touch packet IRQ=%u flags=0x%x count=%u point=0x%x xy=%u,%u status=%d request=%u\n",
            high,h[0],h[2]&15,p[0],p[2]|((unsigned)p[3]<<8),p[4]|((unsigned)p[5]<<8),status,touch.chip.request);
    }
    if(status==1 && high && !touch.fallback){touch.fallback=1;printf("YukinoXNU: touch IRQ high; checked SPI polling active\n");}
    if(status<0 && touch.errors<3){
        ++touch.errors;
        printf("YukinoXNU: touch packet rejected error=%d flags=0x%x point=0x%x request=%u\n",
            status,touch.chip.header[0],touch.chip.point[0],touch.chip.request);
    }
    return touch.controller.failed ? -3:status;
}
void yukino_touch_bounds(lk_u32 *x,lk_u32 *y){*x=touch.bounds[0];*y=touch.bounds[1];}
void yukino_touch_diagnostics(struct lk_touch_diagnostics *out)
{
#define COPY(field) out->field=__atomic_load_n(&diagnostic.field,__ATOMIC_RELAXED)
    COPY(ready);COPY(status);COPY(irq);COPY(polls);COPY(packets);COPY(frames);COPY(rejected);
    COPY(flags);COPY(point);COPY(x);COPY(y);COPY(request);
#undef COPY
}
