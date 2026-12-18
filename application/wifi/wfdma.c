/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2021 MediaTek Inc.
 * MT6639 shipping gen4m WFDMA profile, verified against corot production
 * mt6639WpdmaConfig/mt6639WfdmaManualPrefetch. Polled firmware queues only.
 */
#include <lk/wifi_dma.h>
#include <lk/wifi_scan.h>
#include <lk/wifi_station.h>
#define BASE 0x7c024000U
#define TX_TABLE(q) ((q)*0x1000U)
#define RX_TABLE 0x2000U
#define TX_BUFFER(q,n) (0x4000U+(q)*0x10000U+(n)*0x1000U)
#define RX_BUFFER(n) (0x24000U+(n)*0x1000U)
#define MG_TABLE(q) (0x3000U+(q)*0x200U)
#define MG_BUFFER(q,n) (0xa4000U+(q)*0x20000U+(n)*0x1000U)
#define MG_COUNT 32U
static lk_u32 le(const unsigned char *p){return p[0]|(lk_u32)p[1]<<8|(lk_u32)p[2]<<16|(lk_u32)p[3]<<24;}
static void put(unsigned char *p,lk_u32 v){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static int rd(struct lk_wifi_dma *d,unsigned off,lk_u32 *v)
{int e=d->io.regs.read32(d->io.regs.context,BASE+off,v);return e ? e:(*v==~0U ? -2:0);}
static int wr(struct lk_wifi_dma *d,unsigned off,lk_u32 v)
{return d->io.regs.write32(d->io.regs.context,BASE+off,v);}
static unsigned char *mem(struct lk_wifi_dma *d,unsigned off){return (unsigned char *)d->io.memory+off;}
static void sync(struct lk_wifi_dma *d,unsigned off,unsigned n,int cpu){d->io.sync(d->io.context,off,n,cpu);}
static void pause_us(struct lk_wifi_dma *d,unsigned n){d->io.regs.delay_us(d->io.regs.context,n);}
static lk_u64 now(struct lk_wifi_dma *d){return d->io.regs.time_us(d->io.regs.context);}
static int idle(struct lk_wifi_dma *d)
{
    lk_u64 start=now(d);
    for(unsigned i=0;i<10000;++i){int e=rd(d,0x208,&d->glo);if(e)return e;
        if(!(d->glo&10))return 0;
        if(now(d)-start>=100000)return -3;
        pause_us(d,10);
    }return -3;
}
int lk_wifi_dma_stop(struct lk_wifi_dma *d)
{
    if(!d || !d->io.bus_master)return -1;
    int error=0,e;lk_u32 glo;
    if(rd(d,0x208,&glo))error=-2;
    else if(wr(d,0x204,0) || wr(d,0x208,glo&~5U) || idle(d))error=-3;
    /* Always revoke PCI bus mastering, including timeout/disconnect. Caller
     * must keep allocations pinned and reset the card if quiescence failed. */
    e=d->io.bus_master(d->io.context,0);if(e)error=e;
    d->active=0;d->runtime=0;return error;
}
int lk_wifi_dma_start(const struct lk_wifi_dma_io *io,struct lk_wifi_dma *d)
{
    if(!io || !d || !io->memory || io->bytes<LK_WIFI_DMA_BYTES || !io->physical ||
       (io->physical&4095) || io->physical>0x100000000ULL-LK_WIFI_DMA_BYTES || ((lk_uptr)io->memory&127) ||
       !io->cache_line || io->cache_line>128 || (io->cache_line&(io->cache_line-1)) ||
       !io->sync || !io->bus_master || !io->regs.read32 || !io->regs.write32 || !io->regs.time_us || !io->regs.delay_us)return -1;
    *d=(struct lk_wifi_dma){.io=*io,.stage=1};
    if(io->bus_master(io->context,0))return -2;
    d->stage=2;int e=lk_wifi_dma_stop(d);if(e)return e;
    d->stage=3;
    /* Own only a freshly reset device, with all other ring counts disabled. */
    for(unsigned i=0;i<22;++i)if(wr(d,0x304+i*16,0))return -2;
    for(unsigned i=0;i<12;++i)if(wr(d,0x504+i*16,0))return -2;
    for(unsigned i=0;i<LK_WIFI_DMA_BYTES;++i)((unsigned char *)io->memory)[i]=0;
    for(unsigned q=0;q<2;++q)for(unsigned i=0;i<LK_WIFI_TX_COUNT;++i)put(mem(d,TX_TABLE(q)+16*i+4),0x80000000U);
    for(unsigned i=0;i<LK_WIFI_RX_COUNT;++i){unsigned char *p=mem(d,RX_TABLE+16*i);
        put(p,(lk_u32)(io->physical+RX_BUFFER(i)));put(p+4,4096U<<16);}
    sync(d,0,LK_WIFI_DMA_BYTES,0);
    d->stage=4;
    /* Exact prefetch allocations from production corot, including inactive
     * rings. Counts remain zero for every ring we don't own. */
    static const struct {unsigned off;lk_u32 value;} profile[]={
        {0x690,8},{0x694,0x00800008},{0x698,0x01000008},{0x69c,0x01800004},
        {0x6a0,0x01c00004},{0x6a4,0x02000004},{0x6a8,0x02400004},
        {0x640,0x02800004},{0x600,0x02c00010},{0x604,0x03c00010},
        {0x608,0x04c00004},{0x60c,0x05000004},{0x620,0x05400010},
        {0x624,0x06400010},{0x628,0x07400004},{0x638,0x07800004},{0x63c,0x07c00004},
        {0x298,0xff0},{0x29c,0x1ffff},{0x2b4,0x9c800404},{0x2b8,0x44}};
    for(unsigned i=0;i<sizeof(profile)/sizeof(profile[0]);++i)if(wr(d,profile[i].off,profile[i].value))return -2;
    if(wr(d,0x20c,~0U) || wr(d,0x280,~0U))return -2;
    for(unsigned q=0;q<2;++q){unsigned off=0x300+(15+q)*16;
        if(wr(d,off,(lk_u32)(io->physical+TX_TABLE(q))) || wr(d,off+4,LK_WIFI_TX_COUNT) || wr(d,off+8,0))return -2;
        lk_u32 index;if(rd(d,off+12,&index) || index)return -4;
    }
    if(wr(d,0x560,(lk_u32)(io->physical+RX_TABLE)) || wr(d,0x564,LK_WIFI_RX_COUNT) || wr(d,0x568,LK_WIFI_RX_COUNT-1))return -2;
    lk_u32 index;if(rd(d,0x56c,&index) || index)return -4;
    d->stage=5;
    /* Byte order/burst/writeback/clock flags from production. Firmware scatter
     * bypasses the data scheduler; no data queues or RF frames are submitted. */
    lk_u32 cfg=0x5030ba70U;
    if(wr(d,0x204,0) || wr(d,0x208,cfg))return -2;
    d->stage=6;
    if(io->bus_master(io->context,1)){(void)io->bus_master(io->context,0);return -2;}
    d->active=1;
    if(wr(d,0x208,cfg|5) || rd(d,0x208,&d->glo) || (d->glo&5)!=5){(void)lk_wifi_dma_stop(d);return -2;}
    d->stage=7;return 0;
}
static int receive(struct lk_wifi_dma *d,void *event,unsigned capacity,unsigned *size,unsigned seq,unsigned kind,unsigned eid)
{
    unsigned n=d->rx_head,desc=RX_TABLE+16*n;
    sync(d,desc,16,1);lk_u32 flags=le(mem(d,desc+4));d->last_descriptor=flags;
    if(!(flags&0x80000000U))return 1;
    ++d->rx_done;d->rx_error=0;
    for(unsigned i=0;i<4;++i)d->rx_descriptor[i]=le(mem(d,desc+i*4));
    unsigned bytes=(flags>>16)&0x3fff;d->rx_bytes=bytes;
    unsigned buffer=RX_BUFFER(n);sync(d,buffer,4096,1);
    /* Snapshot a bounded owned buffer even when the device's length is bad;
     * never use that untrusted length as a copy or cache-maintenance size. */
    for(unsigned i=0;i<16;++i)d->rx_words[i]=le(mem(d,buffer+i*4));
    const unsigned char *p=mem(d,buffer+32);
    unsigned declared=0;int match=0,frame=0;d->rx_declared=0;
    if(!(flags&0x40000000U)){d->rx_error=1;return -5;}
    /* Runtime first classifies the outer RXD; ROM has its own wire layout. */
    if(kind){
        if(bytes<4 || bytes>4096){d->rx_error=2;return -5;}
        lk_u32 rxd=le(mem(d,buffer));unsigned total=rxd&0xffff;
        if(total<4 || total>bytes || bytes-total>3){d->rx_error=5;return -5;}
        /* Event ring also carries other RX packet classes. Classify the RXD
         * before reading an event header, as the production receive path does. */
        /* The same MCU RX queue carries SW_FRAME management packets. They
         * have a complete RXD, not a12-byte event header. Preserve them for
         * the scan owner instead of counting/discarding every beacon. */
        if(kind==2 && ((rxd>>16&0x380fU)==0x3801U || (rxd>>27)==2)){
            if(total>capacity)return -6;
            for(unsigned i=0;i<total;++i)((unsigned char *)event)[i]=mem(d,buffer)[i];
            *size=total;match=1;frame=1;goto consumed;
        }
        if(!lk_wifi_runtime_event_type(rxd>>16))goto consumed;
    }
    /* Runtime event header12 versus ROM header8 plus one status byte. */
    unsigned minimum=kind ? 12U:9U;
    if(bytes<32+minimum || bytes>4096){d->rx_error=2;return -5;}
    declared=p[0]|(unsigned)p[1]<<8;d->rx_declared=declared;
    unsigned type=p[2]|(unsigned)p[3]<<8;
    if(kind ? !lk_wifi_runtime_event_type(type):!lk_wifi_event_type(type)){d->rx_error=3;return -5;}
    unsigned length;
    /* ROM event byte counts may include the RXD. Strip it exactly once;
     * allow at most DWORD transfer padding, not arbitrary trailing data. */
    if(declared>=32+minimum && declared<=bytes && bytes-declared<=3)length=declared-32;
    else if(declared>=minimum && declared<=bytes-32 && bytes-32-declared<=3)length=declared;
    else{d->rx_error=4;return -5;}
    /* The startup capability event may be unsolicited: production dispatches
     * by unified event ID. Polling accepts other events for the owner to drain. */
    match=kind==2 || (kind==1 ? (p[4]==eid && (p[6]&2)):
        kind==4 ? (p[4]==1 && p[5]==seq && (p[6]&2) && !(p[6]&4) &&
                    length==20 && (p[12]|(unsigned)p[13]<<8)==eid):p[5]==seq);
    if(match){if(length>capacity)return -6;
        for(unsigned i=0;i<length;++i)((unsigned char *)event)[i]=p[i];
        ((unsigned char *)event)[0]=(unsigned char)length;
        ((unsigned char *)event)[1]=(unsigned char)(length>>8);
        *size=length;
    }
consumed:
    if(!match)++d->discarded;
    ++d->rx;d->rx_head=(n+1)%LK_WIFI_RX_COUNT;
    /* All eight descriptors in this 128B group have completed. Device cannot
     * revisit them until CIDX is published after the entire group is clean. */
    if(!(d->rx_head&7)){
        unsigned first=n&~7U;sync(d,RX_TABLE+first*16,128,1);
        for(unsigned i=first;i<first+8;++i){unsigned char *r=mem(d,RX_TABLE+i*16);
            put(r+4,4096U<<16);put(r+8,0);put(r+12,0);}
        sync(d,RX_TABLE+first*16,128,0);
        if(wr(d,0x568,n))return -2;
    }
    return frame ? 3:match ? 0:(kind ? 2:1);
}
static int exchange(void *context,const void *packet,unsigned bytes,void *event,unsigned capacity,unsigned *received,unsigned kind)
{
    struct lk_wifi_dma *d=context;
    if(!d || !d->active || d->failed || !packet || !received || (!bytes || bytes>LK_WIFI_COMMAND_SIZE) || (event && (capacity<(kind ? 12U:9U) || bytes<(kind ? 48U:64U))) || (!event && (capacity || bytes>LK_WIFI_SCATTER_SIZE)))return -1;
    *received=0;const unsigned char *p=packet;unsigned q=event || kind ? 0:1,n=d->tx_head[q],buffer=TX_BUFFER(q,n),desc=TX_TABLE(q)+16*n;
    d->stage=10;d->last_tx_ring=15+q;
    for(unsigned i=0;i<bytes;++i)mem(d,buffer)[i]=p[i];
    sync(d,buffer,bytes,0);
    put(mem(d,desc),(lk_u32)(d->io.physical+buffer));put(mem(d,desc+4),(bytes<<16)|0x40000000U);
    put(mem(d,desc+8),0);put(mem(d,desc+12),0);sync(d,desc,16,0);
    unsigned next=(n+1)%LK_WIFI_TX_COUNT;
    int error=wr(d,0x308+(15+q)*16,next);if(error)goto failed;
    d->stage=11;lk_u64 start=now(d);
    for(unsigned count=0;;++count){
        sync(d,desc,16,1);d->last_descriptor=le(mem(d,desc+4));
        if(d->last_descriptor&0x80000000U)break;
        if(count>=20000 || now(d)-start>=1000000){error=-3;goto failed;}
        pause_us(d,50);
    }
    ++d->tx;d->tx_head[q]=next;
    if(!event){if(kind)d->stage=14;return 0;}
    /* Shipping wlanConfigWifiFunc gives WIFI_START 3000ms for its reply.
     * Do not resend a start command after timeout or treat readiness as ACK. */
    unsigned budget=kind || p[36]==2 ? LK_WIFI_START_ACK_US:1000000U;
    d->stage=12;start=now(d);
    for(unsigned count=0;count<budget/50 && now(d)-start<budget;++count){
        error=receive(d,event,capacity,received,p[39],kind,kind==4 ? (p[34]|(unsigned)p[35]<<8):0x43);if(!error){d->stage=14;return 0;}
        if(error!=1 && error!=2)goto failed;
        pause_us(d,50);
    }
    error=-3;
failed:
    d->failed=1;(void)rd(d,0x208,&d->glo);(void)rd(d,0x200,&d->interrupts);return error;
}

int lk_wifi_dma_exchange(void *context,const void *packet,unsigned bytes,void *event,unsigned capacity,unsigned *received)
{
    struct lk_wifi_dma *d=context;if(!d || d->runtime)return -1;
    return exchange(d,packet,bytes,event,capacity,received,0);
}
int lk_wifi_dma_runtime_begin(struct lk_wifi_dma *d)
{
    if(!d || !d->active || d->failed || d->runtime || d->stage!=14)return -1;
    d->runtime=1;return 0;
}
int lk_wifi_dma_runtime_exchange(struct lk_wifi_dma *d,const void *packet,unsigned bytes,void *event,unsigned capacity,unsigned *received)
{
    if(!d || !d->runtime || !event || bytes!=56)return -1;
    return exchange(d,packet,bytes,event,capacity,received,1);
}
int lk_wifi_dma_nvram_send(struct lk_wifi_dma *d,const void *packet,unsigned bytes)
{
    if(!d || !d->runtime || !packet || bytes!=1556)return -1;
    const unsigned char *p=packet;
    if(le(p)!=(1556U|(2U<<23)) || le(p+4)!=(1U<<14) || p[32]!=0xf4 || p[33]!=5 ||
       p[34]!=0x2e || p[35] || p[37]!=0xa0 || p[43]!=6 || le(p+48) || le(p+52)!=0x05e00000)return -1;
    unsigned ignored=0;return exchange(d,packet,bytes,0,0,&ignored,3);
}
int lk_wifi_dma_control_exchange(struct lk_wifi_dma *d,const void *packet,unsigned bytes,void *event,unsigned capacity,unsigned *received)
{
    if(!d || !d->runtime || !packet || !event || capacity<20)return -1;
    const unsigned char *p=packet;
    if(bytes==152 || bytes==100 || bytes==60){
        unsigned char expected[152];unsigned used=0;int e;
        if(bytes==152)e=lk_wifi_domain_packet(expected,sizeof(expected),p[39],p+48,&used);
        else if(bytes==100)e=lk_wifi_bss_packet(expected,sizeof(expected),p[39],p+90,p[56],&used);
        else e=lk_wifi_rx_filter_packet(expected,sizeof(expected),p[39],&used);
        if(e || used!=bytes)return -1;
        for(unsigned i=0;i<used;++i)if(p[i]!=expected[i])return -1;
        return exchange(d,packet,bytes,event,capacity,received,4);
    }
    if(bytes==LK_WIFI_CALIBRATION_BYTES){
        unsigned char expected[LK_WIFI_CALIBRATION_BYTES];unsigned used;
        if(lk_wifi_calibration_packet(expected,sizeof(expected),p[39],&used))return -1;
        /* Whitelist only selecting existing factory eFuse contents. Never
         * pass arbitrary ACCESS tags, replacement calibration or fuse data. */
        for(unsigned i=0;i<used;++i)if(p[i]!=expected[i])return -1;
        return exchange(d,packet,bytes,event,capacity,received,4);
    }
    if(bytes!=64)return -1;
    if(le(p)!=(64U|(2U<<23)) || le(p+4)!=(1U<<14) || p[32]!=32 || p[33] || p[35] ||
       p[37]!=0xa0 || p[43]!=7 || p[54]!=12 || p[55])return -1;
    if(p[34]==0x0b){if(le(p+48) || le(p+52)!=0x000c0003 || le(p+56) || le(p+60))return -1;}
    else if(p[34]==1){
        if(le(p+48)!=0xff00 || p[52] || p[53] || p[56]>1 || p[57] || (p[58]&1))return -1;
        unsigned any=0;for(unsigned i=58;i<64;++i)any|=p[i];if(!any)return -1;
    }else return -1;
    return exchange(d,packet,bytes,event,capacity,received,4);
}
int lk_wifi_dma_runtime_poll(struct lk_wifi_dma *d,void *event,unsigned capacity,unsigned *received)
{
    if(!d || !d->runtime || !d->active || d->failed || !event || !received || capacity<12)return -1;
    *received=0;int e=receive(d,event,capacity,received,256,2,0);
    if(e<0)d->failed=1;
    return e;
}
int lk_wifi_dma_management_begin(struct lk_wifi_dma *d)
{
    if(!d || !d->active || !d->runtime || d->failed)return -1;
    if(d->management)return 0;
    /* Program only previously disabled rings. Buffer ranges are inside the
     * same permanent DMA arena and disjoint from command/event buffers. */
    for(unsigned q=0;q<2;++q){
        lk_u32 count,index;unsigned off=0x540+q*16;
        if(rd(d,off+4,&count) || count || rd(d,off+12,&index) || index)return -4;
    }
    for(unsigned q=0;q<2;++q){
        unsigned off=0x540+q*16;
        for(unsigned i=0;i<MG_COUNT;++i){unsigned char *p=mem(d,MG_TABLE(q)+16*i);
            put(p,(lk_u32)(d->io.physical+MG_BUFFER(q,i)));put(p+4,4096U<<16);put(p+8,0);put(p+12,0);}
        sync(d,MG_BUFFER(q,0),MG_COUNT*4096,0);sync(d,MG_TABLE(q),MG_COUNT*16,0);
        if(wr(d,off,(lk_u32)(d->io.physical+MG_TABLE(q))) || wr(d,off+8,MG_COUNT-1) || wr(d,off+4,MG_COUNT)){
            d->failed=1;return -2;
        }
    }
    d->management=1;return 0;
}
int lk_wifi_dma_management_poll(struct lk_wifi_dma *d,void *bytes,unsigned capacity,unsigned *received)
{
    if(!d || !d->management || !d->active || d->failed || !bytes || !received || capacity<4096)return -1;
    *received=0;
    for(unsigned q=0;q<2;++q){
        unsigned n=d->management_head[q],desc=MG_TABLE(q)+16*n;
        sync(d,desc,16,1);lk_u32 flags=le(mem(d,desc+4));if(!(flags&0x80000000U))continue;
        unsigned count=flags>>16&0x3fff;
        if(!(flags&0x40000000U) || count<32 || count>4096){d->failed=1;return -5;}
        sync(d,MG_BUFFER(q,n),4096,1);
        for(unsigned i=0;i<count;++i)((unsigned char *)bytes)[i]=mem(d,MG_BUFFER(q,n))[i];
        d->management_head[q]=(n+1)%MG_COUNT;++d->management_received;
        /* Eight descriptors form an indivisible cache line ownership group. */
        if(!(d->management_head[q]&7)){
            unsigned first=n&~7U;sync(d,MG_TABLE(q)+16*first,128,1);
            for(unsigned i=first;i<first+8;++i){unsigned char *p=mem(d,MG_TABLE(q)+16*i);
                put(p+4,4096U<<16);put(p+8,0);put(p+12,0);}
            sync(d,MG_TABLE(q)+16*first,128,0);
            if(wr(d,0x548+q*16,n)){d->failed=1;return -2;}
        }
        *received=count;return 0;
    }
    return 1;
}
int lk_wifi_dma_scan_send(struct lk_wifi_dma *d,const void *packet,unsigned bytes)
{
    if(!d || !d->management || !d->runtime || !packet || (bytes!=120 && bytes!=60))return -1;
    unsigned char expected[120];unsigned used;
    const unsigned char *p=packet;
    int e=bytes==120 ? lk_wifi_scan_packet(expected,sizeof(expected),p[39],&used):
        lk_wifi_scan_cancel_packet(expected,sizeof(expected),p[39],p[48],&used);
    if(e)return -1;
    for(unsigned i=0;i<used;++i)if(expected[i]!=((const unsigned char *)packet)[i])return -1;
    unsigned ignored=0;return exchange(d,packet,bytes,0,0,&ignored,3);
}
int lk_wifi_dma_station_command(struct lk_wifi_dma *d,const struct lk_wifi_station *s,unsigned cmd,unsigned seq,void *scratch,unsigned capacity)
{
    if(!d || !d->management || !d->runtime)return -1;
    unsigned used=0,ignored=0;int e=lk_wifi_station_command_packet(s,cmd,seq,scratch,capacity,&used);
    if(!e)e=exchange(d,scratch,used,0,0,&ignored,3);
    /* The device has consumed the TX buffer before exchange returns. Do not
     * leave key material in our retained ring or command scratch. */
    if(cmd==LK_WIFI_STA_PAIRWISE_KEY || cmd==LK_WIFI_STA_GROUP_KEY){
        lk_wifi_secret_clear(scratch,used);
        if(!e){unsigned slot=(d->tx_head[0]+LK_WIFI_TX_COUNT-1)%LK_WIFI_TX_COUNT;
            lk_wifi_secret_clear(mem(d,TX_BUFFER(0,slot)),used);sync(d,TX_BUFFER(0,slot),used,0);}
    }
    return e;
}
int lk_wifi_dma_station_frame(struct lk_wifi_dma *d,const void *frame,unsigned bytes,int management,int protected,void *scratch,unsigned capacity)
{
    if(!d || !d->management || !d->runtime)return -1;
    unsigned used=0,ignored=0;int e=lk_wifi_station_tx_packet(frame,bytes,management,protected,scratch,capacity,&used);
    /* nicTxCmdDataFrame assigns a data PID even without a host TX handler.
     * Rotate in1..31; zero is reserved. No extra packet-global state. */
    if(!e && !management)put((unsigned char *)scratch+20,1U+d->tx%31U);
    if(!e)e=exchange(d,scratch,used,0,0,&ignored,3);
    return e;
}
