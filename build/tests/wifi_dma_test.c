#include <lk/wifi_dma.h>
#include <lk/wifi_nvram.h>
#include <lk/wifi_scan.h>
#include <lk/wifi_station.h>
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#define BASE 0x7c024000U
#define PA 0x48000000U
struct model {
    unsigned char *cpu,*device;lk_u32 regs[1024];lk_u64 now;
    unsigned master,enables,rx_index,rx_rearms,expected_size;
    unsigned char expected[LK_WIFI_COMMAND_SIZE];
    int stuck,stall_tx,stall_rx,bad_rx,stale,expect_reply;
    unsigned inclusive,compact,padding,bad_type,bad_declared,no_last,legacy,captured;
    unsigned reply_delay,pending,runtime_ack,bad_eid,unsolicited,unified_bad,captured_sleep,inject_sleep,other_rx,bad_rxd;lk_u64 reply_due;
    unsigned control_ack,bad_cid,fw_status,management_tx;
};
static lk_u32 le(const unsigned char *p){return p[0]|(lk_u32)p[1]<<8|(lk_u32)p[2]<<16|(lk_u32)p[3]<<24;}
static void put(unsigned char *p,lk_u32 n){for(unsigned i=0;i<4;++i)p[i]=n>>(i*8);}
static void ack(struct model *m,const unsigned char *packet,int stale)
{
    unsigned n=m->rx_index,desc=m->regs[0x560/4]-PA+n*16;assert(desc+16<=LK_WIFI_DMA_BYTES);
    unsigned char *r=m->device+desc;assert(!(le(r+4)&0x80000000U));
    unsigned buf=le(r)-PA;assert(buf+4096<=LK_WIFI_DMA_BYTES);
    unsigned payload=m->compact ? 9:12,bytes=32+payload+m->padding;
    unsigned declared=payload+(m->inclusive ? 32:0);
    unsigned char *p=m->device+buf;memset(p,0,64);
    p[32]=m->bad_declared ? 0:declared;
    if(!m->bad_type){if(m->legacy)p[35]=0xe0;else p[34]=7;}
    p[36]=packet[36]==0x10 ? 4:(packet[36]==4 ? 3:1);p[37]=packet[39]-(stale ? 1:0);p[40]=packet[36]==0x10 ? 2:0;
    if(m->runtime_ack){
        assert(packet[34]==0x0e && packet[35]==0 && packet[37]==0xa0 && packet[43]==2);
        /* Runtime unified capability response: fixed event12 + count4 + MAC12. */
        bytes=60;memset(p,0,64);put(p,0x3800003c);p[32]=28;p[35]=0x38;
        p[36]=m->bad_eid ? 0x44:0x43;p[37]=packet[39]-(stale ? 1:0);p[38]=m->unified_bad ? 0:(m->unsolicited ? 6:2);
        p[44]=1;p[48]=7;p[50]=12;p[52]=2;p[57]=0x55;
    }
    if(m->control_ack){
        bytes=52;memset(p,0,64);put(p,0x38000034);p[32]=20;p[35]=0x38;
        p[36]=m->bad_eid ? 0x43:1;p[37]=packet[39]-(stale ? 1:0);
        p[38]=m->unified_bad ? 0:(m->unsolicited ? 6:2);
        p[44]=packet[34]+m->bad_cid;p[45]=packet[35];put(p+48,m->fw_status);
    }
    if(m->captured_sleep){
        /* b5a535d photo: complete 56-byte unsolicited SLEEP_NOTIFY RX.
         * RXD count56, event count24/type3800, EID0b/seq0/option6, tag0/len8/state1. */
        static const unsigned char wire[56]={
            0x38,0,0,0x38,
            [32]=0x18,[35]=0x38,[36]=0x0b,[38]=6,[50]=8,[52]=1};
        memcpy(p,wire,sizeof(wire));bytes=sizeof(wire);
    }
    if(m->other_rx){memset(p,0,64);put(p,0x20000010);bytes=16;}
    if(m->bad_rxd)put(p,0x38000000);
    if(m->captured){
        /* Photo from 159f4c4: exact 44-byte ROM semaphore RX, including RXD.
         * Type 0007, EID 04, sequence 01, status 02. Not a fabricated E000 ACK. */
        static const unsigned char wire[44]={
            0x2c,0,0,0x38,0,0,0,0,0,0,0,0,0,0,0,0,
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
            0x0c,0,7,0,4,1,0,0,2,0,0,0};
        assert(!stale && packet[36]==0x10 && packet[39]==1);
        memcpy(p,wire,sizeof(wire));bytes=sizeof(wire);
    }
    put(r+4,0x80000000U|(m->no_last ? 0:0x40000000U)|((m->bad_rx ? 5000U:bytes)<<16));
    m->rx_index=(n+1)%128;m->regs[0x56c/4]=m->rx_index;
}
static int rd(void *ctx,lk_u32 addr,lk_u32 *out)
{
    struct model *m=ctx;
    if(addr==0x7c0600f0){*out=3;return 0;}
    assert(addr>=BASE && addr<BASE+0x1000 && !(addr&3));*out=m->regs[(addr-BASE)/4];
    if(m->stuck && addr==BASE+0x208)*out|=10;
    return 0;
}
static int wr(void *ctx,lk_u32 addr,lk_u32 value)
{
    struct model *m=ctx;assert(addr>=BASE && addr<BASE+0x1000 && !(addr&3));unsigned off=addr-BASE;
    m->regs[off/4]=value;
    if(off==0x20c){for(unsigned i=0;i<22;++i)m->regs[(0x30c+i*16)/4]=0;}
    if(off==0x280){for(unsigned i=0;i<12;++i)m->regs[(0x50c+i*16)/4]=0;}
    if((off==0x3f8 || off==0x408) && m->master){
        assert(m->master && (m->regs[0x208/4]&5)==5);unsigned ring=(off-0x308)/16;
        unsigned didx=m->regs[(off+4)/4];assert(value<16 && value==(didx+1)%16);
        unsigned table=m->regs[(0x300+ring*16)/4]-PA;assert(table<0x2000);
        unsigned char *desc=m->device+table+didx*16;lk_u32 flags=le(desc+4);
        assert(!(flags&0x80000000U) && (flags&0x40000000U));unsigned length=(flags>>16)&0x3fff;
        unsigned offset=le(desc)-PA;assert(offset+length<=LK_WIFI_DMA_BYTES && length==m->expected_size);
        const unsigned char *packet=m->device+offset;assert(!memcmp(packet,m->expected,length));
        if(m->management_tx){
            /* Firmware management routing, checked independently of the
             * production builder used to populate expected[]. */
            assert(!(le(packet)>>25) && (le(packet+20)&(1U<<9)) && (le(packet+4)&4095)==2);
            assert((le(packet+20)&255)>=32 && (le(packet+20)&255)<=127);
        }
        if(!m->stall_tx){put(desc+4,flags|0x80000000U);m->regs[(off+4)/4]=value;
            if(m->expect_reply && !m->stall_rx){
                if(m->reply_delay){assert(!m->pending);m->pending=1;m->reply_due=m->now+m->reply_delay;}
                else{
                    if((m->runtime_ack || m->control_ack) && m->inject_sleep){m->captured_sleep=1;ack(m,packet,0);m->captured_sleep=0;}
                    if(m->stale)ack(m,packet,1);
                    ack(m,packet,0);
                }
            }
        }
    }
    return 0;
}
static lk_u64 time_us(void *ctx){return ((struct model *)ctx)->now;}
static void delay(void *ctx,unsigned us)
{
    struct model *m=ctx;m->now+=us;
    if(m->pending && m->now>=m->reply_due){assert(m->master);ack(m,m->expected,0);m->pending=0;}
}
static int master(void *ctx,int enabled)
{struct model *m=ctx;if(enabled){assert((m->regs[0x208/4]&5)==0);++m->enables;}m->master=enabled;return 0;}
static void sync(void *ctx,unsigned off,unsigned n,int cpu)
{
    struct model *m=ctx;assert(off<=LK_WIFI_DMA_BYTES && n<=LK_WIFI_DMA_BYTES-off);
    unsigned start=off&~127U,end=(off+n+127)&~127U;
    if(cpu)memcpy(m->cpu+start,m->device+start,end-start);
    else{
        if(m->master && off>=0x2000 && off<0x2800){
            assert(n==128 && !(off&127));++m->rx_rearms;
            for(unsigned at=off;at<off+n;at+=16){assert(le(m->device+at+4)&0x80000000U);assert(le(m->cpu+at+4)==(4096U<<16));}
        }
        memcpy(m->device+start,m->cpu+start,end-start);
    }
}
struct transfer {struct model *m;struct lk_wifi_dma *dma;};
static int exchange(void *ctx,const void *packet,unsigned size,void *reply,unsigned cap,unsigned *got)
{
    struct transfer *t=ctx;assert(size<=sizeof(t->m->expected));memcpy(t->m->expected,packet,size);t->m->expected_size=size;t->m->expect_reply=reply!=0;
    return lk_wifi_dma_exchange(t->dma,packet,size,reply,cap,got);
}
static int ready(void *ctx){(void)ctx;return 0;}
static void pause_us(void *ctx,unsigned us){((struct transfer *)ctx)->m->now+=us;}
static void init(struct model *m,struct lk_wifi_dma_io *io)
{
    memset(m,0,sizeof(*m));m->cpu=aligned_alloc(4096,LK_WIFI_DMA_BYTES);m->device=aligned_alloc(4096,LK_WIFI_DMA_BYTES);assert(m->cpu && m->device);
    memset(m->cpu,0x55,LK_WIFI_DMA_BYTES);memset(m->device,0xaa,LK_WIFI_DMA_BYTES);
    *io=(struct lk_wifi_dma_io){{m,rd,wr,time_us,delay},m,m->cpu,PA,LK_WIFI_DMA_BYTES,128,sync,master};
}
static void close_model(struct model *m){free(m->cpu);free(m->device);}
static void command(struct transfer *t,unsigned seq,int expected)
{
    unsigned char packet[68],payload[4]={1},reply[64];unsigned bytes,got;
    assert(!lk_wifi_init_packet(packet,sizeof(packet),0x10,seq,payload,4,&bytes));
    int e=exchange(t,packet,bytes,reply,sizeof(reply),&got);assert(e==expected);
    if(!e){unsigned status;assert(!lk_wifi_init_result(reply,got,4,seq,&status) && status==2);}
}
int main(int argc,char **argv)
{
    struct model m;struct lk_wifi_dma_io io;struct lk_wifi_dma d;struct transfer t={&m,&d};
    init(&m,&io);assert(!lk_wifi_dma_start(&io,&d) && d.active && m.enables==1);
    for(unsigned i=0;i<520;++i)command(&t,i&255,0);
    assert(d.tx==520 && d.rx==520 && m.rx_rearms==65);
    assert(!lk_wifi_dma_stop(&d) && !m.master && !d.active);close_model(&m);
    init(&m,&io);m.captured=1;assert(!lk_wifi_dma_start(&io,&d));command(&t,1,0);
    assert(d.rx==1 && d.rx_bytes==44 && d.rx_declared==12 && d.rx_words[0]==0x3800002c && d.rx_words[8]==0x0007000c && d.rx_words[9]==0x104 && d.rx_words[10]==2);
    assert(!lk_wifi_dma_stop(&d));close_model(&m);
    /* A management SW_FRAME on MCU ring6 used to be silently discarded.
     * Preserve its original RXD and payload, recycle cache groups over wraps,
     * and don't let it be mistaken for a unified firmware event. */
    init(&m,&io);assert(!lk_wifi_dma_start(&io,&d));command(&t,12,0);assert(!lk_wifi_dma_runtime_begin(&d));
    for(unsigned i=0;i<260;++i){
        unsigned index=m.rx_index,table=m.regs[0x560/4]-PA;
        unsigned char *desc=m.device+table+16*index,*frame=m.device+le(desc)-PA;
        unsigned char expected[80]={};put(expected,0x38010050U);expected[32]=0x80;expected[48]=2;
        expected[53]=(unsigned char)i;expected[64]=100;expected[68]=0;expected[69]=4;
        memcpy(expected+70,"test",4);expected[74]=3;expected[75]=1;expected[76]=6;
        /* Use a complete final vendor IE to reach exactly80 bytes. */
        expected[77]=221;expected[78]=1;expected[79]=0;
        memcpy(frame,expected,sizeof(expected));put(desc+4,0xc0500000U);
        m.rx_index=(index+1)%128;
        unsigned char received[4096];unsigned count=0;
        assert(lk_wifi_dma_runtime_poll(&d,received,sizeof(received),&count)==3 && count==80);
        assert(!memcmp(received,expected,80));
        struct lk_wifi_bss b;assert(!lk_wifi_scan_frame(received,count,&b) && b.channel==6 && b.ssid_bytes==4);
    }
    assert(!lk_wifi_dma_stop(&d));close_model(&m);
    /* Both event types, ROM length conventions, short results and padding.
     * Run each across RX cache groups and ring wrap, not just the first event. */
    for(unsigned mode=0;mode<16;++mode){init(&m,&io);m.legacy=mode>>3;m.inclusive=mode&1;m.compact=(mode>>1)&1;m.padding=(mode>>2)&1 ? 3:0;
        assert(!lk_wifi_dma_start(&io,&d));
        for(unsigned i=0;i<144;++i)command(&t,i&255,0);
        assert(d.rx==144 && d.rx_done==144 && !d.rx_error);
        assert(d.rx_bytes==32+(m.compact ? 9:12)+m.padding && d.rx_declared==(m.compact ? 9U:12U)+(m.inclusive ? 32U:0U));
        assert(!lk_wifi_dma_stop(&d));close_model(&m);
    }
    for(unsigned mode=0;mode<3;++mode){init(&m,&io);m.no_last=mode==0;m.bad_type=mode==1;m.bad_declared=mode==2;
        assert(!lk_wifi_dma_start(&io,&d));command(&t,1,-5);
        assert(d.rx_done==1 && d.rx==0 && d.rx_error==(mode==0 ? 1U:(mode==1 ? 3U:4U)));
        assert(d.rx_descriptor[0]==PA+0x24000 && d.rx_words[10]==2);
        assert(!lk_wifi_dma_stop(&d));close_model(&m);
    }
    /* WIFI_START may reply after the old 1s cutoff. Still require its actual
     * matching ACK; readiness never substitutes for a missing/error event. */
    for(unsigned mode=0;mode<3;++mode){init(&m,&io);m.reply_delay=mode==0 ? 1500000:3500000;
        assert(!lk_wifi_dma_start(&io,&d));
        unsigned char packet[72],body[8]={3,0,0,0,0,0xc0,0x91,0},reply[64];unsigned used,got,status;
        unsigned cid=mode==2 ? 0x10:2;
        assert(!lk_wifi_init_packet(packet,sizeof(packet),cid,12,body,8,&used));
        int e=exchange(&t,packet,used,reply,sizeof(reply),&got);
        if(!mode){assert(!e && !lk_wifi_init_result(reply,got,1,12,&status) && !status && m.now==1500000);}
        else assert(e==-3 && !d.rx && d.failed && m.now==(mode==1 ? LK_WIFI_START_ACK_US:1000000U));
        assert(d.tx==1);assert(!lk_wifi_dma_stop(&d));close_model(&m);
    }
    for(unsigned mode=0;mode<5;++mode){init(&m,&io);assert(!lk_wifi_dma_start(&io,&d));
        assert(lk_wifi_dma_runtime_begin(&d)==-1);command(&t,12,0);assert(!lk_wifi_dma_runtime_begin(&d));
        command(&t,1,-1);m.runtime_ack=1;m.inject_sleep=1;m.stale=mode==1;m.bad_eid=mode==2;m.unsolicited=mode==3;m.unified_bad=mode==4;
        unsigned char packet[56],reply[64];unsigned used,got;
        assert(!lk_wifi_capability_packet(packet,sizeof(packet),13,&used));
        memcpy(m.expected,packet,used);m.expected_size=used;m.expect_reply=1;
        int e=lk_wifi_dma_runtime_exchange(&d,packet,used,reply,sizeof(reply),&got);
        if(mode!=2 && mode!=4){struct lk_wifi_capability c;assert(!e && !lk_wifi_capability_result(reply,got,&c) && c.mac_valid && c.mac[5]==0x55);
            assert(d.discarded==1 && c.sequence==(mode==1 ? 12U:13U));
            if(mode==1)assert(!lk_wifi_dma_runtime_poll(&d,reply,sizeof(reply),&got));
            /* Drain unsolicited runtime events without disturbing a command. */
            m.unsolicited=1;
            for(unsigned i=0;i<260;++i){ack(&m,packet,0);assert(!lk_wifi_dma_runtime_poll(&d,reply,sizeof(reply),&got) && got==28);}
            assert(lk_wifi_dma_runtime_poll(&d,reply,sizeof(reply),&got)==1 && !got);
        }else assert(e==-3 && d.discarded==2 && d.failed);
        assert(!lk_wifi_dma_stop(&d) && !d.runtime);close_model(&m);
    }
    /* Factory NVRAM is a SET on command15 (never scatter16), option6 without
     * ACK. Completion must not fabricate a firmware/calibration reply. */
    for(unsigned failure=0;failure<2;++failure){
        unsigned char nvram[2048]={1,0,1,0,0xb8,0x44,0x33,0x22,0x11,0x66,'C','N'};
        nvram[257]=3;nvram[259]=1;
        unsigned char config[1556];unsigned size;
        assert(!lk_wifi_nvram_packet(nvram,sizeof(nvram),0,14,config,sizeof(config),&size));
        init(&m,&io);assert(!lk_wifi_dma_start(&io,&d));
        assert(lk_wifi_dma_nvram_send(&d,config,size)==-1);
        command(&t,12,0);assert(!lk_wifi_dma_runtime_begin(&d));
        unsigned previous=d.tx;
        config[43]=3;assert(lk_wifi_dma_nvram_send(&d,config,size)==-1 && d.tx==previous);config[43]=6;
        config[34]=0x2d;assert(lk_wifi_dma_nvram_send(&d,config,size)==-1 && d.tx==previous);config[34]=0x2e;
        assert(lk_wifi_dma_nvram_send(&d,config,size-1)==-1 && d.tx==previous);
        m.expect_reply=0;m.expected_size=size;memcpy(m.expected,config,size);m.stall_tx=failure;
        for(unsigned i=0;i<(failure ? 1U:260U);++i){
            int e=lk_wifi_dma_nvram_send(&d,config,size);
            if(failure)assert(e==-3 && d.failed && d.tx==previous);
            else assert(!e && d.last_tx_ring==15 && !d.tx_head[1] && d.rx==1 && d.stage==14);
        }
        assert(!lk_wifi_dma_stop(&d) && !m.master);close_model(&m);
    }
    /* Replay the exact photographed notification without fabricating a cap
     * response: it is consumable by the owner but never a capability result. */
    init(&m,&io);assert(!lk_wifi_dma_start(&io,&d));command(&t,12,0);assert(!lk_wifi_dma_runtime_begin(&d));
    unsigned char packet[56],reply[64];unsigned used,got;struct lk_wifi_capability cap;
    assert(!lk_wifi_capability_packet(packet,sizeof(packet),13,&used));
    m.runtime_ack=1;m.captured_sleep=1;ack(&m,packet,0);
    assert(!lk_wifi_dma_runtime_poll(&d,reply,sizeof(reply),&got) && got==24 && reply[4]==0x0b && reply[6]==6);
    assert(d.rx_bytes==56 && d.rx_words[0]==0x38000038 && d.rx_words[8]==0x38000018 && d.rx_words[9]==0x0006000b && d.rx_words[12]==0x00080000 && d.rx_words[13]==1);
    assert(lk_wifi_capability_result(reply,got,&cap)==-4);
    /* Non-event packet classes are recycled without reading a nonexistent
     * event header. Bad outer byte counts still fail closed. */
    m.captured_sleep=0;m.other_rx=1;
    for(unsigned i=0;i<260;++i){ack(&m,packet,0);assert(lk_wifi_dma_runtime_poll(&d,reply,sizeof(reply),&got)==2 && !got);}
    m.other_rx=0;m.bad_rxd=1;ack(&m,packet,0);
    assert(lk_wifi_dma_runtime_poll(&d,reply,sizeof(reply),&got)==-5 && d.rx_error==5 && d.failed);
    assert(!lk_wifi_dma_stop(&d));close_model(&m);
    /* Correlated CMD_RESULTs, including stale sequence, wrong CID/EID,
     * unsolicited sleep notifications, firmware rejection and both wraps. */
    for(unsigned mode=0;mode<7;++mode){
        init(&m,&io);assert(!lk_wifi_dma_start(&io,&d));command(&t,12,0);
        assert(!lk_wifi_dma_runtime_begin(&d));m.control_ack=1;m.inject_sleep=1;
        m.stale=mode==1;m.bad_eid=mode==2;m.bad_cid=mode==3;
        m.unsolicited=mode==4;m.unified_bad=mode==5;m.fw_status=mode==6 ? 3:0;
        unsigned char control[LK_WIFI_CALIBRATION_BYTES],result[64];unsigned bytes,received;lk_u32 status;
        for(unsigned i=0;i<(mode==0 ? 270U:1U);++i){
            const unsigned char mac[6]={0x02,0xaa,0x11,0x22,0x33,0x44};
            const unsigned char country[]={'C','N'};
            switch(i%6){
            case 0:assert(!lk_wifi_calibration_packet(control,sizeof(control),i&255,&bytes));break;
            case 1:assert(!lk_wifi_device_packet(control,sizeof(control),i&255,mac,(i>>1)&1,&bytes));break;
            case 2:assert(!lk_wifi_basic_config_packet(control,sizeof(control),i&255,&bytes));break;
            case 3:assert(!lk_wifi_domain_packet(control,sizeof(control),i&255,country,&bytes));break;
            case 4:assert(!lk_wifi_rx_filter_packet(control,sizeof(control),i&255,&bytes));break;
            default:assert(!lk_wifi_bss_packet(control,sizeof(control),i&255,mac,(i>>1)&1,&bytes));break;
            }
            memcpy(m.expected,control,bytes);m.expected_size=bytes;m.expect_reply=1;
            if(i%6==0){
                unsigned prior=d.tx;
                control[56]=1;assert(lk_wifi_dma_control_exchange(&d,control,bytes,result,sizeof(result),&received)==-1);control[56]=0;
                control[52]=1;assert(lk_wifi_dma_control_exchange(&d,control,bytes,result,sizeof(result),&received)==-1);control[52]=2;
                control[60]=1;assert(lk_wifi_dma_control_exchange(&d,control,bytes,result,sizeof(result),&received)==-1);control[60]=0;
                assert(d.tx==prior); /* Never submit replacement data or ACCESS. */
            }
            int e=lk_wifi_dma_control_exchange(&d,control,bytes,result,sizeof(result),&received);
            if(mode>=2 && mode<=5){assert(e==-3 && d.failed);break;}
            assert(!e && !lk_wifi_command_result(result,received,control[34],i&255,&status) && status==m.fw_status);
        }
        assert(!lk_wifi_dma_stop(&d));close_model(&m);
    }
    init(&m,&io);m.stale=1;assert(!lk_wifi_dma_start(&io,&d));command(&t,9,0);assert(d.discarded==1 && d.rx==2);assert(!lk_wifi_dma_stop(&d));close_model(&m);
    for(unsigned mode=0;mode<3;++mode){init(&m,&io);m.stall_tx=mode==0;m.stall_rx=mode==1;m.bad_rx=mode==2;
        assert(!lk_wifi_dma_start(&io,&d));command(&t,1,mode==2 ? -5:-3);assert(d.failed);
        unsigned previous=d.tx;command(&t,2,-1);assert(d.tx==previous);
        assert(!lk_wifi_dma_stop(&d) && !m.master);close_model(&m);
    }
    init(&m,&io);m.stuck=1;assert(lk_wifi_dma_start(&io,&d)==-3 && !m.enables && !m.master);close_model(&m);
    init(&m,&io);io.physical=0xfffffffffffff000ULL;assert(lk_wifi_dma_start(&io,&d)==-1 && !m.enables);io.physical=PA;io.cache_line=256;assert(lk_wifi_dma_start(&io,&d)==-1);close_model(&m);
    if(argc==2){FILE *f=fopen(argv[1],"rb");assert(f && !fseek(f,0,SEEK_END));long size=ftell(f);assert(size>0 && size<8*1024*1024);rewind(f);void *p=malloc(size);assert(p && fread(p,1,size,f)==(size_t)size);fclose(f);
        struct lk_wifi_bundle b;assert(!lk_wifi_bundle_open(p,size,&b));init(&m,&io);m.inclusive=1;m.compact=1;m.padding=3;assert(!lk_wifi_dma_start(&io,&d));
        struct lk_wifi_download_io download={&t,exchange,ready,pause_us,LK_WIFI_START_DELAY_CALIBRATION};struct lk_wifi_download status;unsigned char workspace[LK_WIFI_COMMAND_SIZE];
        assert(!lk_wifi_download(&download,&b,workspace,sizeof(workspace),&status));
        assert(status.stage==9 && status.bytes==1923424 && d.tx>900 && d.rx>=12);
        printf("Real firmware through split CPU/device DMA views: TX=%u RX=%u bytes=%u\n",d.tx,d.rx,status.bytes);
        assert(!lk_wifi_dma_stop(&d));close_model(&m);free(p);
    }else assert(argc==1);
    /* AP data queues remain disabled until runtime. Exercise separate CPU/
     * device views over both rings and many wraps; returning one descriptor
     * must never publish a partly-owned cache line. */
    init(&m,&io);assert(!lk_wifi_dma_start(&io,&d));
    assert(lk_wifi_dma_management_begin(&d)==-1);command(&t,12,0);assert(!lk_wifi_dma_runtime_begin(&d));
    assert(!lk_wifi_dma_management_begin(&d) && d.management);
    assert(!lk_wifi_dma_management_begin(&d));
    unsigned char management[4096];unsigned received=0;
    assert(lk_wifi_dma_management_poll(&d,management,sizeof(management),&received)==1);
    for(unsigned i=0;i<1024;++i)for(unsigned q=0;q<2;++q){
        unsigned index=i%32,table=m.regs[(0x540+16*q)/4]-PA;
        unsigned char *desc=m.device+table+index*16;
        assert(!(le(desc+4)&0x80000000U));
        unsigned address=le(desc)-PA;assert(address>=0xa4000 && address+4096<=0xe4000);
        memset(m.device+address,(unsigned char)i,64);put(desc+4,0xc0400000U);
        unsigned before=m.regs[(0x548+16*q)/4];
        assert(!lk_wifi_dma_management_poll(&d,management,sizeof(management),&received) && received==64);
        for(unsigned j=0;j<64;++j)assert(management[j]==(unsigned char)i);
        assert(m.regs[(0x548+16*q)/4]==((index&7)==7 ? index:before));
    }
    unsigned char scan[120];assert(!lk_wifi_scan_packet(scan,sizeof(scan),99,&used));
    m.expected_size=used;memcpy(m.expected,scan,used);m.expect_reply=0;
    assert(!lk_wifi_dma_scan_send(&d,scan,used) && d.last_tx_ring==15);
    scan[56]=1;assert(lk_wifi_dma_scan_send(&d,scan,used)==-1); /* active probes forbidden */
    assert(!lk_wifi_scan_cancel_packet(scan,sizeof(scan),100,99,&used));
    m.expected_size=used;memcpy(m.expected,scan,used);
    assert(!lk_wifi_dma_scan_send(&d,scan,used) && d.last_tx_ring==15);
    scan[56]=1;assert(lk_wifi_dma_scan_send(&d,scan,used)==-1);
    /* Native station submissions use the owned command ring and never wait
     * for/consume asynchronous authentication RX. Key DMA buffers are erased
     * only after device consumption, including every ring wrap. */
    struct lk_wifi_station station={0};station.ap.channel=6;station.gtk_index=1;
    unsigned char scratch[4096];
    for(unsigned i=0;i<32;++i)station.ptk[32+i]=(unsigned char)(i+1);
    for(unsigned i=0;i<270;++i){
        assert(!lk_wifi_station_command_packet(&station,LK_WIFI_STA_PAIRWISE_KEY,i&255,m.expected,sizeof(m.expected),&used));
        m.expected_size=used;unsigned slot=d.tx_head[0],rx=d.rx;
        assert(!lk_wifi_dma_station_command(&d,&station,LK_WIFI_STA_PAIRWISE_KEY,i&255,scratch,sizeof(scratch)));
        assert(d.rx==rx && d.last_tx_ring==15);
        for(unsigned j=0;j<used;++j)assert(!scratch[j] && !m.device[0x4000+slot*4096+j]);
    }
    unsigned char ethernet[60]={0};ethernet[0]=ethernet[6]=2;ethernet[12]=8;
    assert(!lk_wifi_station_tx_packet(ethernet,sizeof(ethernet),0,1,m.expected,sizeof(m.expected),&used));
    assert(used==92 && (le(m.expected)&65535)==92 && (le(m.expected)>>23&3)==2 && (le(m.expected+12)&2));
    m.expected_size=used;
    for(unsigned i=0;i<270;++i){
        put(m.expected+20,1U+d.tx%31U);
        assert(!lk_wifi_dma_station_frame(&d,ethernet,sizeof(ethernet),0,1,scratch,sizeof(scratch)));
        assert((le(scratch+4)&4095)==2 && le(scratch+20)>=1 && le(scratch+20)<=31);
    }
    unsigned char auth[30]={0xb0};auth[26]=1;m.management_tx=1;
    for(unsigned i=0;i<270;++i){
        auth[22]=(unsigned char)(i<<4);auth[23]=(unsigned char)(i>>4);
        assert(!lk_wifi_station_tx_packet(auth,sizeof(auth),1,0,m.expected,sizeof(m.expected),&used));
        m.expected_size=used;assert(!lk_wifi_dma_station_frame(&d,auth,sizeof(auth),1,0,scratch,sizeof(scratch)));
        assert(d.last_tx_ring==15 && !(le(m.expected)>>25));
    }
    assert(!lk_wifi_dma_stop(&d) && !m.master);close_model(&m);
    puts("WFDMA wrap, scan RX cache-line ownership, physical addresses, timeouts and DMA revocation passed");return 0;
}
