/* Native XNU pinned DMA/cache adapter for the portable MT6639 firmware queues. */
#include <lk/wifi_dma.h>
#include <lk/xnu_wifi.h>
#include <lk/wifi_scan.h>
#include <mach/mach_types.h>
#include <vm/pmap.h>
#include <vm/vm_kern.h>
#include <libkern/libkern.h>
#include <sys/random.h>
extern ppnum_t pmap_find_phys(pmap_t,addr64_t);
struct native {
    struct lk_wifi_dma dma;
    struct lk_wifi_download dl;
    struct lk_wifi_probe *probe;
    const struct lk_wifi_register_io *regs;
    int (*master)(void *,int);void *master_context;
    vm_offset_t memory;unsigned last_stage;lk_u64 last_health,scan_started;
    struct lk_wifi_station station;
};
static struct native n;
static int station_command(void *ctx,const struct lk_wifi_station *s,unsigned cmd,unsigned seq)
{
    struct native *v=ctx;v->probe->control_sequence=seq;
    return lk_wifi_dma_station_command(&v->dma,s,cmd,seq,(void *)(v->memory+0xf0000),4096);
}
static int station_frame(void *ctx,const void *frame,unsigned bytes,int management,int protected)
{
    struct native *v=ctx;
    return lk_wifi_dma_station_frame(&v->dma,frame,bytes,management,protected,(void *)(v->memory+0xf3000),4096);
}
static int station_random(void *ctx,void *bytes,unsigned n){(void)ctx;read_random(bytes,n);return 0;}
static void station_status(void *ctx,const struct lk_wifi_station_status *s)
{
    struct native *v=ctx;yukino_wifi_network_station(s);
    if(s->phase!=LK_WIFI_STA_FAILED)return;
    /* The one ring owner takes read-only queue snapshots after failure.
     * Distinguish no DMA arrival from a received frame rejected by the host;
     * no reset, CIDX update or packet/key dump is performed here. */
    for(unsigned ring=4;ring<=6;++ring){
        lk_u32 count=~0U,cidx=~0U,didx=~0U;unsigned base=0x7c024500U+ring*16;
        int a=v->regs->read32(v->regs->context,base+4,&count);
        int b=v->regs->read32(v->regs->context,base+8,&cidx);
        int c=v->regs->read32(v->regs->context,base+12,&didx);
        printf("YukinoXNU: WiFi RX ring%u count=%x CIDX=%x DIDX=%x head=%u read_rc=%d/%d/%d\n",
            ring,count,cidx,didx,ring==6 ? v->dma.rx_head:v->dma.management_head[ring-4],a,b,c);
    }
}
static void station_input(void *ctx,const void *p,unsigned n){(void)ctx;yukino_wifi_network_input(p,n);}
static int disconnect_wait(void)
{
    n.station.now=n.regs->time_us(n.regs->context);
    lk_wifi_station_disconnect(&n.station,0);
    /* Worker only: no BSD/IOKit lock held, all other RX still gets drained. */
    for(unsigned i=0;n.station.status.phase==LK_WIFI_STA_DISCONNECTING && i<220;++i){
        int e=yukino_wifi_runtime_poll(n.probe);if(e){
            lk_wifi_station_tick(&n.station,n.station.deadline);return e;}
        if(n.station.status.phase==LK_WIFI_STA_DISCONNECTING)n.regs->delay_us(n.regs->context,1000);
    }
    if(n.station.status.phase==LK_WIFI_STA_DISCONNECTING)lk_wifi_station_tick(&n.station,n.station.deadline);
    return 0;
}
int yukino_wifi_runtime_join(struct lk_wifi_probe *p,const struct lk_wifi_join *j,const struct lk_wifi_bss *b)
{
    if(!p || n.probe!=p || !p->control_ready || !p->device_active || p->scan_active)return -1;
    int e=0;if(n.station.status.phase==LK_WIFI_STA_RUN || n.station.status.phase==LK_WIFI_STA_DISCONNECTING)e=disconnect_wait();
    if(!e)e=lk_wifi_dma_management_begin(&n.dma);if(e)return e;
    const struct lk_wifi_station_io io={&n,station_command,station_frame,station_random,station_status,station_input};
    n.station.sequence=p->control_sequence;
    return lk_wifi_station_begin(&n.station,&io,p->nvram.mac,j,b,n.regs->time_us(n.regs->context));
}
void yukino_wifi_runtime_disconnect(void){(void)disconnect_wait();}
int yukino_wifi_runtime_output(const void *p,unsigned bytes){return lk_wifi_station_output(&n.station,p,bytes);}
void yukino_wifi_runtime_data_counts(unsigned *tx,unsigned *rx)
{*tx=n.station.status.data_tx;*rx=n.station.status.rx;}
static void scan_frame(struct lk_wifi_probe *p,const void *frame,unsigned bytes)
{
    (void)lk_wifi_station_receive(&n.station,frame,bytes,n.regs->time_us(n.regs->context));
    if(!p->scan_active)return;
    ++p->scan_raw;struct lk_wifi_bss b;
    if(lk_wifi_scan_frame(frame,bytes,&b)){++p->scan_rejected;return;}
    ++p->scan_received;yukino_wifi_network_scan_bss(&b);
}
static void cache(void *ctx,unsigned off,unsigned bytes,int cpu)
{
    struct native *n=ctx;
    if(off>LK_WIFI_DMA_BYTES || bytes>LK_WIFI_DMA_BYTES-off)panic("WiFi DMA range outside owned allocation");
    lk_u64 ctr=__builtin_arm_rsr64("CTR_EL0");lk_uptr line=4ULL<<((ctr>>16)&15);
    lk_uptr begin=(n->memory+off)&~(line-1),end=n->memory+off+bytes;
    for(lk_uptr at=begin;bytes && at<end;at+=line){
        if(cpu)__asm__ volatile("dc ivac,%0"::"r"(at):"memory");
        else __asm__ volatile("dc cvac,%0"::"r"(at):"memory");
    }
    __asm__ volatile("dsb sy":::"memory");
}
static int bus_master(void *ctx,int enable){struct native *n=ctx;return n->master(n->master_context,enable);}
static void pause_us(void *ctx,unsigned us){struct native *n=ctx;n->regs->delay_us(n->regs->context,us);}
static int exchange(void *ctx,const void *packet,unsigned bytes,void *reply,unsigned capacity,unsigned *received)
{
    struct native *n=ctx;
    if(n->probe->cancelled && n->probe->cancelled(n->probe->cancel_context))return -15;
    n->probe->stage=100+n->dl.stage;
    if(n->last_stage!=n->dl.stage || !(n->dl.commands%128)){
        char line[112];snprintf(line,sizeof(line),"WIFI firmware stage=%u commands=%u bytes=%u TX=%u RX=%u",n->dl.stage,n->dl.commands,n->dl.bytes,n->dma.tx,n->dma.rx);
        printf("YukinoXNU: %s\n",line);yukino_ui_wifi(line);n->last_stage=n->dl.stage;
    }
    if(n->dl.stage==7 && bytes==72){
        const unsigned char *p=packet;
        lk_u32 flags=p[64]|(lk_u32)p[65]<<8|(lk_u32)p[66]<<16|(lk_u32)p[67]<<24;
        lk_u32 entry=p[68]|(lk_u32)p[69]<<8|(lk_u32)p[70]<<16|(lk_u32)p[71]<<24;
        printf("YukinoXNU: WiFi START flags=%x entry=%x seq=%u ACK_budget_us=%u\n",flags,entry,p[39],LK_WIFI_START_ACK_US);
    }
    return lk_wifi_dma_exchange(&n->dma,packet,bytes,reply,capacity,received);
}
static int ready(void *ctx)
{
    struct native *n=ctx;lk_u64 start=n->regs->time_us(n->regs->context);
    for(unsigned i=0;i<3000;++i){lk_u32 value;
        if(n->probe->cancelled && n->probe->cancelled(n->probe->cancel_context))return -15;
        if(n->regs->read32(n->regs->context,0x7c0600f0,&value))return -2;
        n->probe->sync=value;if(value==~0U)return -2;if((value&3)==3)return 0;
        if(n->regs->time_us(n->regs->context)-start>=3000000)break;
        pause_us(ctx,1000);
    }return -3;
}
enum control_kind { CONTROL_OWN_MAC,CONTROL_BASIC,CONTROL_CALIBRATION,CONTROL_DOMAIN,CONTROL_RX_FILTER,CONTROL_BSS };
static int control(struct lk_wifi_probe *probe,enum control_kind kind,unsigned active)
{
    if(n.probe!=probe || !probe->runtime_ready)return -1;
    if(probe->cancelled && probe->cancelled(probe->cancel_context))return -15;
    void *packet=(void *)(n.memory+0xf0000),*event=(void *)(n.memory+0xf1000);
    unsigned used=0,received=0,seq=++probe->control_sequence&255;
    static const unsigned ids[]={1,0x0b,0x2d,0x15,8,2};
    static const char *names[]={"own MAC","basic config","factory eFuse calibration","factory country/channel domain","directed/multicast RX filter","BSS activation"};
    unsigned cid=ids[kind];int e;
    switch(kind){
    case CONTROL_BASIC:e=lk_wifi_basic_config_packet(packet,LK_WIFI_COMMAND_SIZE,seq,&used);break;
    case CONTROL_CALIBRATION:e=lk_wifi_calibration_packet(packet,LK_WIFI_COMMAND_SIZE,seq,&used);break;
    case CONTROL_DOMAIN:e=lk_wifi_domain_packet(packet,LK_WIFI_COMMAND_SIZE,seq,probe->nvram.country,&used);break;
    case CONTROL_RX_FILTER:e=lk_wifi_rx_filter_packet(packet,LK_WIFI_COMMAND_SIZE,seq,&used);break;
    case CONTROL_BSS:e=lk_wifi_bss_packet(packet,LK_WIFI_COMMAND_SIZE,seq,probe->nvram.mac,active,&used);break;
    default:e=lk_wifi_device_packet(packet,LK_WIFI_COMMAND_SIZE,seq,probe->nvram.mac,active,&used);break;
    }
    if(!e)e=lk_wifi_dma_control_exchange(&n.dma,packet,used,event,LK_WIFI_RUNTIME_EVENT_MAX,&received);
    probe->command_status=~0U;
    if(!e)e=lk_wifi_command_result(event,received,cid,seq,&probe->command_status);
    if(!e && probe->command_status)e=-7;
    if(!e && kind==CONTROL_OWN_MAC)probe->device_active=active;
    printf("YukinoXNU: WiFi %s seq=%u status=%x rc=%d\n",names[kind],seq,probe->command_status,e);
    return e;
}
int yukino_wifi_runtime_enable(struct lk_wifi_probe *probe,unsigned active)
{
    if(!probe || !probe->control_ready || active>1)return -1;
    /* Shipping activation is DEVINFO -> BSS, deactivation the reverse.
     * A DEVINFO-only transition leaves firmware's channel owner inconsistent. */
    int e=active ? 0:disconnect_wait();
    if(!e)e=control(probe,active ? CONTROL_OWN_MAC:CONTROL_BSS,active);
    if(!e)e=control(probe,active ? CONTROL_BSS:CONTROL_OWN_MAC,active);
    return e;
}
int yukino_wifi_runtime_scan(struct lk_wifi_probe *p)
{
    if(!p || n.probe!=p || !p->control_ready || !p->device_active || p->scan_active)return -1;
    int e=lk_wifi_dma_management_begin(&n.dma);
    unsigned used=0,seq=++p->control_sequence&255;
    void *packet=(void *)(n.memory+0xf0000);
    if(!e)e=lk_wifi_scan_packet(packet,LK_WIFI_COMMAND_SIZE,seq,&used);
    if(!e)e=lk_wifi_dma_scan_send(&n.dma,packet,used);
    if(!e){p->scan_active=1;p->scan_done=0;p->scan_sequence=seq;p->scan_received=0;p->scan_channels=0;
        p->scan_raw=p->scan_rejected=p->scan_firmware_beacons=p->scan_firmware_state=0;
        p->scan_error=0;n.scan_started=n.regs->time_us(n.regs->context);}
    printf("YukinoXNU: WiFi passive scan seq=%u channels=1..11 rc=%d\n",seq,e);
    return e;
}
int yukino_wifi_download_native(const struct lk_wifi_register_io *regs,int (*master)(void *,int),void *ctx,const struct lk_wifi_bundle *bundle,const void *nvram,unsigned nvram_bytes,struct lk_wifi_probe *probe)
{
    if(!regs || !master || !bundle || !probe)return -1;
    if(n.memory)return -16;
    n=(struct native){.regs=regs,.master=master,.master_context=ctx,.probe=probe};
    probe->stage=70;
    /* Permanent and below4GiB: the firmware-test owner runs once. Even a dead
     * controller cannot DMA into freed/reassigned memory after an error. */
    if(kmem_alloc_contig(kernel_map,&n.memory,LK_WIFI_DMA_BYTES,PAGE_MASK,
        (ppnum_t)(0xffffffffULL>>PAGE_SHIFT),0,KMA_DATA|KMA_ZERO|KMA_PERMANENT,VM_KERN_MEMORY_IOKIT)!=KERN_SUCCESS)return -12;
    ppnum_t first=pmap_find_phys(kernel_pmap,n.memory);
    lk_u64 physical=ptoa_64(first);probe->dma_physical=physical;
    if(!first || physical>0x100000000ULL-LK_WIFI_DMA_BYTES)return -12;
    for(unsigned off=0;off<LK_WIFI_DMA_BYTES;off+=PAGE_SIZE)
        if(ptoa_64(pmap_find_phys(kernel_pmap,n.memory+off))!=physical+off)return -12;
    struct lk_wifi_dma_io io={.regs=*regs,.context=&n,.memory=(void *)n.memory,.physical=physical,
        .bytes=LK_WIFI_DMA_BYTES,.cache_line=4U<<((__builtin_arm_rsr64("CTR_EL0")>>16)&15),.sync=cache,.bus_master=bus_master};
    printf("YukinoXNU: WiFi DMA pinned PA=%llx bytes=%u cacheline=%u\n",physical,LK_WIFI_DMA_BYTES,io.cache_line);
    int error=lk_wifi_dma_start(&io,&n.dma);probe->stage=70+n.dma.stage;
    if(!error){const struct lk_wifi_download_io download={&n,exchange,ready,pause_us,LK_WIFI_START_DELAY_CALIBRATION};
        error=lk_wifi_download(&download,bundle,(void *)(n.memory+0xf0000),LK_WIFI_COMMAND_SIZE,&n.dl);
        probe->stage=100+n.dl.stage;probe->boot_test=!error;
    }
    if(!error && probe->cancelled && probe->cancelled(probe->cancel_context))error=-15;
    if(!error){
        probe->stage=120;error=lk_wifi_dma_runtime_begin(&n.dma);
        unsigned used=0,received=0,seq=(n.dl.sequence+1)&255;
        void *packet=(void *)(n.memory+0xf0000),*event=(void *)(n.memory+0xf1000);
        if(!error)error=lk_wifi_capability_packet(packet,LK_WIFI_COMMAND_SIZE,seq,&used);
        printf("YukinoXNU: WiFi unified NIC capability query seq=%u\n",seq);
        if(!error){probe->stage=121;error=lk_wifi_dma_runtime_exchange(&n.dma,packet,used,event,LK_WIFI_RUNTIME_EVENT_MAX,&received);}
        if(!error){probe->stage=122;error=lk_wifi_capability_result(event,received,&probe->capability);}
        if(!error){probe->runtime_ready=1;probe->runtime_bytes=received;probe->stage=123;n.last_health=regs->time_us(regs->context);
            const struct lk_wifi_capability *c=&probe->capability;
            printf("YukinoXNU: WiFi runtime capabilities tags=%u known=%x product=%x FW=%x/%u MAC=%02x:%02x:%02x:%02x:%02x:%02x valid=%u NSS=%u 5GHz=%u HE=%u EHT=%u\n",
                c->tags,c->known,c->product,c->fw_version,c->fw_build,c->mac[0],c->mac[1],c->mac[2],c->mac[3],c->mac[4],c->mac[5],c->mac_valid,c->nss,c->band5,c->he,c->eht);
        }
    }
    if(!error && nvram){
        struct lk_wifi_nvram cfg={0};
        probe->stage=124;error=lk_wifi_nvram_open(nvram,nvram_bytes,&cfg);
        if(!error && !cfg.enabled)error=-4;
        for(unsigned i=0;!error && i<cfg.tags;++i){
            if(probe->cancelled && probe->cancelled(probe->cancel_context)){error=-15;break;}
            void *packet=(void *)(n.memory+0xf0000);unsigned used=0;
            error=lk_wifi_nvram_packet(nvram,nvram_bytes,i,(n.dl.sequence+2+i)&255,packet,LK_WIFI_COMMAND_SIZE,&used);
            if(!error)error=lk_wifi_dma_nvram_send(&n.dma,packet,used);
            if(!error){++probe->nvram_submitted;error=yukino_wifi_runtime_poll(probe);}
        }
        if(!error)probe->stage=125;
        printf("YukinoXNU: WiFi NVRAM fragments TX-complete=%u/%u rc=%d\n",
            probe->nvram_submitted,cfg.tags,error);
    }
    if(!error && nvram && probe->nvram_stage==5 && probe->nvram_submitted==probe->nvram.tags){
        probe->control_sequence=n.dl.sequence+1+probe->nvram.tags;
        /* Firmware was started with START_DELAY_CALIBRATION. NVRAM fragment
         * consumption does not resume RF calibration: shipping gen4m sends
         * EFUSE BUFFER MODE before enabling the interface. */
        probe->stage=129;yukino_ui_wifi("WIFI factory eFuse RF calibration starting");
        error=control(probe,CONTROL_CALIBRATION,0);
        if(!error){probe->stage=126;error=control(probe,CONTROL_BASIC,0);}
        if(!error){probe->stage=130;error=control(probe,CONTROL_DOMAIN,0);}
        if(!error){probe->stage=131;error=control(probe,CONTROL_RX_FILTER,0);}
        if(!error){probe->stage=127;error=control(probe,CONTROL_OWN_MAC,1);}
        if(!error){probe->stage=132;error=control(probe,CONTROL_BSS,1);}
        if(!error){probe->control_ready=1;probe->stage=128;}
    }
    /* Read the actual post-command state even when START never returned ACK.
     * Keep its error: a ready bit cannot substitute for a validated reply. */
    lk_u32 live_sync;
    int sync_error=regs->read32(regs->context,0x7c0600f0,&live_sync);
    probe->sync=sync_error ? ~0U:live_sync;
    printf("YukinoXNU: WiFi post-download sync=%x read_rc=%d\n",probe->sync,sync_error);
    probe->dma_stage=n.dma.stage;probe->download_stage=n.dl.stage;probe->commands=n.dl.commands;
    probe->transferred=n.dl.bytes;probe->tx=n.dma.tx;probe->rx=n.dma.rx;
    probe->rx_done=n.dma.rx_done;probe->rx_error=n.dma.rx_error;
    probe->rx_bytes=n.dma.rx_bytes;probe->rx_declared=n.dma.rx_declared;
    probe->rx_header=n.dma.rx_words[8];probe->rx_event=n.dma.rx_words[9]&0xffff;
    printf("YukinoXNU: WiFi firmware rc=%d stage=%u cmd=%u status=%x bytes=%u TX=%u RX=%u discard=%u sync=%x\n",
        error,n.dl.stage,n.dl.commands,n.dl.status,n.dl.bytes,n.dma.tx,n.dma.rx,n.dma.discarded,probe->sync);
    printf("YukinoXNU: WiFi DMA stage=%u ring=%u descriptor=%x GLO=%x IS=%x\n",
        n.dma.stage,n.dma.last_tx_ring,n.dma.last_descriptor,n.dma.glo,n.dma.interrupts);
    if(error && n.dma.rx_done){
        printf("YukinoXNU: WiFi last RX validation=%u done=%u DMAbytes=%u declared=%u DMAD=%08x %08x %08x %08x\n",
            n.dma.rx_error,n.dma.rx_done,n.dma.rx_bytes,n.dma.rx_declared,
            n.dma.rx_descriptor[0],n.dma.rx_descriptor[1],n.dma.rx_descriptor[2],n.dma.rx_descriptor[3]);
        for(unsigned i=0;i<16;i+=4)printf("YukinoXNU: WiFi RX +%02x: %08x %08x %08x %08x\n",i*4,
            n.dma.rx_words[i],n.dma.rx_words[i+1],n.dma.rx_words[i+2],n.dma.rx_words[i+3]);
    }
    /* A successful runtime query transfers this pinned arena to the native
     * IOService worker. On any error, revoke DMA before board GPIO restore. */
    if(!error && probe->runtime_ready)return 0;
    probe->runtime_ready=0;probe->control_ready=0;
    if(n.dma.io.bus_master){int stop=lk_wifi_dma_stop(&n.dma);if(stop && !error)error=stop;}
    else (void)master(ctx,0);
    return error;
}

int yukino_wifi_runtime_poll(struct lk_wifi_probe *probe)
{
    if(!probe || n.probe!=probe || !probe->runtime_ready)return -1;
    lk_u64 now=n.regs->time_us(n.regs->context);
    if(now-n.last_health>=5000000){
        lk_u32 sync;int e=n.regs->read32(n.regs->context,0x7c0600f0,&sync);n.last_health=now;
        if(e || sync==~0U || (sync&3)!=3)return -2;
        probe->sync=sync;
    }
    void *event=(void *)(n.memory+0xf1000);
    /* Bounded drain; data RX rings remain disabled until their owner exists. */
    for(unsigned i=0;i<32;++i){unsigned bytes=0;
        int e=lk_wifi_dma_runtime_poll(&n.dma,event,4096,&bytes);
        if(e==1)break;
        if(e==2)continue;
        if(e==3){scan_frame(probe,event,bytes);continue;}
        if(e)return e;
        ++probe->runtime_events;
        (void)lk_wifi_station_event(&n.station,event,bytes,now);
        if(probe->scan_active){unsigned channels=0;
            int done=lk_wifi_scan_done(event,bytes,probe->scan_sequence,&channels);
            if(!done){probe->scan_channels=channels;probe->scan_done=1;
                /* Fixed BASIC tag fields: firmware scan state and beacon
                 * count separate RF reception from host parsing/filtering. */
                const unsigned char *p=event;unsigned at=16;
                while(at+12<=bytes){unsigned tag=p[at]|(unsigned)p[at+1]<<8,len=p[at+2]|(unsigned)p[at+3]<<8;
                    if(!tag){probe->scan_firmware_state=p[at+5];memcpy(&probe->scan_firmware_beacons,p+at+8,4);break;}
                    if(len<4 || len>bytes-at)break;at+=len;}
            }
            else if(done<0)probe->scan_error=done;
        }
    }
    if(n.dma.management){
        void *frame=(void *)(n.memory+0xf2000);
        for(unsigned i=0;i<64;++i){unsigned bytes=0;
            int e=lk_wifi_dma_management_poll(&n.dma,frame,4096,&bytes);
            if(e==1)break;if(e)return e;
            scan_frame(probe,frame,bytes);
        }
    }
    if(probe->scan_active && (probe->scan_done || probe->scan_error || now-n.scan_started>=6000000)){
        int e=probe->scan_error;
        if(!probe->scan_done && !e)e=-3;
        if(!probe->scan_done){
            void *packet=(void *)(n.memory+0xf0000);unsigned used=0;
            int cancel=lk_wifi_scan_cancel_packet(packet,LK_WIFI_COMMAND_SIZE,
                ++probe->control_sequence&255,probe->scan_sequence,&used);
            if(!cancel)cancel=lk_wifi_dma_scan_send(&n.dma,packet,used);
            printf("YukinoXNU: WiFi scan cancel seq=%u rc=%d (submission only)\n",probe->scan_sequence,cancel);
        }
        probe->scan_active=0;probe->scan_error=e;
        yukino_wifi_network_scan_complete(e,probe->scan_channels,probe->scan_received);
        printf("YukinoXNU: WiFi scan done seq=%u channels=%u beacons=%u rc=%d\n",
            probe->scan_sequence,probe->scan_channels,probe->scan_received,e);
        printf("YukinoXNU: WiFi scan RX raw=%u parsed=%u rejected=%u firmware_beacons=%u state=%u\n",
            probe->scan_raw,probe->scan_received,probe->scan_rejected,probe->scan_firmware_beacons,probe->scan_firmware_state);
        probe->scan_done=0;
    }
    lk_wifi_station_tick(&n.station,now);
    return 0;
}
int yukino_wifi_native_stop(void)
{
    if(n.probe){n.probe->runtime_ready=0;n.probe->control_ready=0;}
    int error=n.dma.active ? lk_wifi_dma_stop(&n.dma):0;
    n.probe=0;return error;
}
