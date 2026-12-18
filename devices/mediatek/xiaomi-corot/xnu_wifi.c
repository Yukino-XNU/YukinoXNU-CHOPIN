/* Native corot PCIe0/MT6639 bring-up owner; no association or data TX. */
#include <lk/xnu_wifi.h>
#include <lk/wifi_runtime.h>
#include <lk/ext4.h>
#include <lk/xnu_storage.h>
#include <platform/pcie.h>
#include <pexpert/device_tree.h>
#include <libkern/libkern.h>
extern unsigned long ml_io_map(unsigned long,unsigned long);
extern void IOSleep(unsigned int);
struct bank {lk_uptr base;unsigned size;};
static lk_u32 read32(void *ctx,unsigned off)
{
    struct bank *b=ctx;if(off>b->size-4 || (off&3))return 0xffffffffU;
    lk_u32 value=*(volatile lk_u32 *)(b->base+off);
    __asm__ volatile("dmb oshld":::"memory");return value;
}
static void write32(void *ctx,unsigned off,lk_u32 value)
{
    struct bank *b=ctx;if(off>b->size-4 || (off&3))return;
    __asm__ volatile("dmb oshst":::"memory");*(volatile lk_u32 *)(b->base+off)=value;
    __asm__ volatile("dsb osh":::"memory");
}
static lk_u64 usec(void *unused)
{
    (void)unused;lk_u64 t,h;__asm__ volatile("mrs %0,cntpct_el0":"=r"(t));
    __asm__ volatile("mrs %0,cntfrq_el0":"=r"(h));return h ? t/h*1000000+t%h*1000000/h:0;
}
static void delay(void *ctx,unsigned us)
{
    if(us>=1000){IOSleep((us+999)/1000);return;}
    lk_u64 start=usec(ctx);for(unsigned n=0;n<100000 && usec(ctx)-start<us;++n)__asm__ volatile("yield");
}
static int chip_read(void *context,lk_u32 chip,lk_u32 *out)
{
    struct bank *b=context;lk_u32 off;
    if(!out || b->size<4 || lk_wifi_mt6639_bus_address(chip,4,&off) || off>b->size-4)return -1;
    *out=read32(context,off);return *out==~0U ? -2:0;
}
static int chip_write(void *context,lk_u32 chip,lk_u32 value)
{
    struct bank *b=context;lk_u32 off;
    if(b->size<4 || lk_wifi_mt6639_bus_address(chip,4,&off) || off>b->size-4)return -1;
    write32(context,off,value);return 0;
}
static int master(void *ctx,int enable){return lk_mtk_pcie_bus_master(ctx,enable);}
/* The registered native driver owns these contexts beyond initial probing.
 * No DMA callback may retain a stack bank/PCIe/GPIO context. */
static struct bank banks[8],bar;
static struct lk_pcie_io io[8];
static struct lk_wifi_register_io chip;
static struct lk_wifi_power power;
/* Factory configuration stays private to the board owner. Never publish raw
 * calibration, mutate nvdata, or substitute a generic firmware template. */
static struct lk_ext4 nvfs;
static struct lk_native_partition nvpart;
static unsigned char nvdata[LK_WIFI_NVRAM_MAX];
static void board_nvram(struct lk_wifi_probe *s)
{
    s->nvram_stage=1;
    int e=yukino_storage_partition_open("nvdata",&nvpart);
    if(!e){s->nvram_stage=2;const struct lk_ext4_io io={&nvpart,nvpart.bytes,yukino_storage_partition_read};
        e=lk_ext4_open(&nvfs,&io);}
    if(!e){s->nvram_dirty=nvfs.needs_recovery;s->nvram_stage=3;
        /* A dirty journal may contain a newer calibration record. No replay
         * and no RF programming from an uncommitted factory filesystem. */
        if(s->nvram_dirty)e=LK_BLOCK_BUSY;
        else {unsigned size=0;e=lk_ext4_file(&nvfs,"/APCFG/APRDEB/WIFI",nvdata,sizeof(nvdata),&size);
            if(!e){s->nvram_stage=4;e=lk_wifi_nvram_open(nvdata,size,&s->nvram);}}
    }
    s->nvram_error=e;
    if(e){memset(nvdata,0,sizeof(nvdata));
        printf("YukinoXNU: WiFi nvdata read-only stage=%u rc=%d journal_pending=%u\n",s->nvram_stage,e,s->nvram_dirty);}
    else {s->nvram_stage=5;const struct lk_wifi_nvram *n=&s->nvram;
        yukino_wifi_publish_mac(n->mac);
        printf("YukinoXNU: WiFi factory NVRAM bytes=%u version=%u/%u tags=%u enabled=%u MAC=%02x:%02x:%02x:%02x:%02x:%02x (not programmed)\n",
            n->size,n->version,n->peer_version,n->tags,n->enabled,n->mac[0],n->mac[1],n->mac[2],n->mac[3],n->mac[4],n->mac[5]);}
}
int yukino_wifi_board_stop(void)
{
    int e=yukino_wifi_native_stop();int cleanup=lk_wifi_power_end(&power);
    return e ? e:cleanup;
}
int yukino_wifi_board_probe(struct lk_wifi_probe *s,const struct lk_wifi_bundle *bundle)
{
    DTEntry node;const void *p;unsigned n;lk_u64 regs[16];lk_u32 pins[3];
    if(!s)return -1;s->stage=3;
    if(SecureDTLookupEntry(NULL,"/wlan",&node)!=kSuccess ||
       SecureDTGetProperty(node,"compatible",&p,&n)!=kSuccess || n!=sizeof("xiaomi,corot-mt6639") ||
       memcmp(p,"xiaomi,corot-mt6639",n))return -1;
    if(SecureDTGetProperty(node,"registers",&p,&n)!=kSuccess || n!=sizeof(regs))return -1;
    memcpy(regs,p,n);
    const lk_u64 expected[]={0x1c001000,0x1000,0x1c00c000,0x1000,0x112e0000,0x1000,
        0x1c00d000,0x1000,0x11100000,0x1000,0x11110000,0x1000,0x112f0000,0x4000,0x10005000,0x1000};
    if(memcmp(regs,expected,sizeof(regs)) || SecureDTGetProperty(node,"pins",&p,&n)!=kSuccess || n!=sizeof(pins))return -1;
    memcpy(pins,p,n);if(pins[0]!=239 || pins[1]!=241 || pins[2]!=159)return -1;
    board_nvram(s);
    for(unsigned i=0;i<8;++i){
        banks[i]=(struct bank){ml_io_map(regs[i*2],regs[i*2+1]),(unsigned)regs[i*2+1]};
        if(!banks[i].base)return -2;
        io[i]=(struct lk_pcie_io){&banks[i],read32,write32,usec,delay};
    }
    if(!usec(0))return -2;
    struct lk_gpio_io gpio_io={&banks[7],read32,write32,delay};
    struct lk_gpio_state pmic;
    if(lk_mtk_gpio_snapshot(&gpio_io,pins[1],&pmic))return -2;
    s->power=pmic.output|(pmic.direction<<1)|(pmic.input<<2)|(pmic.mode<<4);
    int error=lk_wifi_power_begin(&gpio_io,pins,&power);s->inherited=power.inherited;
    printf("YukinoXNU: WiFi power rc=%d inherited=%x changed=%x\n",error,power.inherited,power.changed);
    if(error)return error;
    struct mt6985_pcie_banks all={io[0],io[1],io[2],io[3],io[4],io[5],io[6]};
    struct mt6985_pcie_state state={0};error=mt6985_pcie_start(&all,&state);
    s->stage=10+state.stage;s->link=state.link;
    printf("YukinoXNU: WiFi PCIe stage=%u rc=%d PHY=%x MAC=%x protect=%x link=%x LTSSM=%x\n",
        state.stage,error,state.phy,state.mac,state.protect,state.link,state.ltssm);
    if(error)goto restore;
    struct lk_pcie_endpoint ep={0};error=lk_mtk_pcie_endpoint(&io[6],0x30000000,0x03c00000,&ep);
    s->stage=40+ep.stage;s->vendor=ep.vendor;s->device=ep.device;s->bar=ep.bar_address;s->size=ep.bar_size;
    if(error)goto restore;
    {bar=(struct bank){ml_io_map(ep.bar_address,ep.bar_size),ep.bar_size};s->stage=50;
        if(!bar.base){error=-2;goto restore;}
        chip=(struct lk_wifi_register_io){&bar,chip_read,chip_write,usec,delay};
        struct lk_wifi_rom rom={0};error=lk_wifi_mt6639_rom_start(&chip,&rom);
        s->stage=60+rom.stage;s->rom=rom.index;s->own=rom.own;s->sync=rom.sync;
        printf("YukinoXNU: WiFi ROM stage=%u rc=%d index=%x own=%x sync=%x\n",rom.stage,error,rom.index,rom.own,rom.sync);
        if(!error){
            if(ep.vendor!=0x14c3 || ep.device!=0x6639 || ep.bar_size<0x200000){error=-8;s->stage=69;}
            else {int config=s->nvram_stage==5 && !s->nvram_error && s->nvram.enabled;
                error=yukino_wifi_download_native(&chip,master,&io[6],bundle,config ? nvdata:NULL,config ? s->nvram.size:0,s);}
        }
    }
restore:
    if(!error && s->runtime_ready)return 0;
    {int cleanup=yukino_wifi_board_stop();if(cleanup && !error)error=cleanup;}
    return error;
}
