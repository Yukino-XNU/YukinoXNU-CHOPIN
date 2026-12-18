/* SPDX-License-Identifier: GPL-2.0-only
 * Wire facts from pinned gen4m scan_fsm/nic_uni_cmd_event/nic_rxd_v3.
 * Host state and bounded iOS serialization are implemented here. */
#include <lk/wifi_scan.h>
#include <lk/wifi_runtime.h>
#include <lk/wifi_station.h>
static unsigned u16(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
static void put16(unsigned char *p,unsigned v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);}
static void put32(unsigned char *p,lk_u32 v){put16(p,v);put16(p+2,v>>16);}
int lk_wifi_scan_packet(void *bytes,unsigned capacity,unsigned seq,unsigned *used)
{
    if(!bytes || !used || capacity<120 || seq>255)return -1;
    unsigned char *p=bytes;for(unsigned i=0;i<120;++i)p[i]=0;
    put32(p,120U|(2U<<23));put32(p+4,1U<<14);
    p[32]=88;p[34]=0x16;p[37]=0xa0;p[39]=(unsigned char)seq;p[43]=6;
    p[48]=(unsigned char)seq; /* scan sequence, BSS0 */
    put16(p+52,1);put16(p+54,20); /* passive=0; zero probe requests */
    put16(p+60,120);put16(p+62,120);put16(p+64,4000);
    put16(p+72,11);put16(p+74,16);
    for(unsigned i=76;i<82;++i)p[i]=255; /* broadcast BSSID */
    p[83]=4; /* CFG_SCAN_OOB_MAX_NUM in the shipping driver */
    put16(p+88,12);put16(p+90,32);p[92]=4;p[93]=11;
    for(unsigned i=0;i<11;++i){p[96+2*i]=1;p[97+2*i]=(unsigned char)(i+1);}
    *used=120;return 0;
}
int lk_wifi_scan_cancel_packet(void *bytes,unsigned capacity,unsigned seq,unsigned scan,unsigned *used)
{
    if(!bytes || !used || capacity<60 || seq>255 || scan>255)return -1;
    unsigned char *p=bytes;for(unsigned i=0;i<60;++i)p[i]=0;
    put32(p,60U|(2U<<23));put32(p+4,1U<<14);put16(p+32,28);
    p[34]=0x16;p[37]=0xa0;p[39]=(unsigned char)seq;p[43]=6;
    p[48]=(unsigned char)scan;put16(p+52,2);put16(p+54,8);
    *used=60;return 0;
}
int lk_wifi_scan_done(const void *bytes,unsigned size,unsigned seq,unsigned *channels)
{
    if(!bytes || !channels || size<12 || size>LK_WIFI_RUNTIME_EVENT_MAX || seq>255)return -1;
    const unsigned char *p=bytes;
    if(u16(p)!=size || !lk_wifi_runtime_event_type(u16(p+2)))return -5;
    if(p[4]!=14 || !(p[6]&2))return 1;
    if(size<16)return -5;
    if(p[12]!=seq)return 1;
    unsigned at=16,count=0,found=0;
    while(at<size){
        if(size-at<4)return -5;
        unsigned tag=u16(p+at),n=u16(p+at+2);if(n<4 || n>size-at)return -5;
        if(!tag){if(found || n!=12)return -5;found=1;count=p[at+4];}
        at+=n;
    }
    if(!found)return -5;
    *channels=count;return 0;
}
int lk_wifi_scan_frame(const void *bytes,unsigned size,struct lk_wifi_bss *out)
{
    if(!out)return -1;
    /* Scan and association must share integrity/CLM/header-offset handling.
     * The former scan-only CLM rejection discarded valid unprotected beacons. */
    struct lk_wifi_rx_packet rx;
    if(lk_wifi_station_rx_packet(bytes,size,&rx))return -5;
    if(rx.ethernet)return 1;
    if(rx.bytes<36 || rx.cipher)return -5;
    const unsigned char *f=rx.data;unsigned n=rx.bytes,at;
    if((u16(f)&0x00fc)!=0x80 && (u16(f)&0x00fc)!=0x50)return 1;
    if((u16(f)&0x4703) || (u16(f+22)&15) || (f[16]&1))return -5;
    unsigned any=0;for(unsigned i=16;i<22;++i)any|=f[i];if(!any)return -5;
    struct lk_wifi_bss b={0};b.channel=rx.channel;b.rssi=rx.rssi;
    b.interval=(unsigned short)u16(f+32);b.capability=(unsigned short)u16(f+34);
    for(unsigned i=0;i<6;++i)b.bssid[i]=f[16+i];
    unsigned ssid=0;at=36;
    while(at<n){
        if(n-at<2 || f[at+1]>n-at-2)return -5;
        unsigned id=f[at],len=f[at+1];const unsigned char *v=f+at+2;
        if(id==0){if(ssid++ || len>32)return -5;b.ssid_bytes=len;for(unsigned i=0;i<len;++i)b.ssid[i]=v[i];}
        if(id==3){if(len!=1)return -5;b.channel=v[0];}
        if(id==1 || id==50)for(unsigned i=0;i<len && b.rate_count<15;++i)b.rates[b.rate_count++]=v[i]&127;
        /* Preserve complete IEs only; never emit a truncated TLV. */
        if(len+2<=LK_WIFI_SCAN_IE_MAX-b.ie_bytes){
            for(unsigned i=0;i<len+2;++i)b.ies[b.ie_bytes+i]=f[at+i];
            b.ie_bytes+=len+2;
        }
        at+=len+2;
    }
    if(!ssid || !b.channel || b.channel>14)return -5;
    *out=b;return 0;
}
int lk_wifi_scan_ios(const struct lk_wifi_bss *b,void *bytes,unsigned capacity,unsigned *used)
{
    if(!b || !bytes || !used || capacity<LK_WIFI_SCAN_IOS_BYTES || b->channel<1 || b->channel>14 ||
       b->ssid_bytes>32 || b->rate_count>15 || b->ie_bytes>1024)return 22;
    unsigned char *p=bytes;for(unsigned i=0;i<LK_WIFI_SCAN_IOS_BYTES;++i)p[i]=0;
    put32(p,1);put32(p+4,1);put32(p+8,b->channel);put32(p+12,8); /* 2GHz */
    put16(p+18,(unsigned)-127);put16(p+22,(unsigned)b->rssi);
    put16(p+24,b->interval);put16(p+26,b->capability);
    for(unsigned i=0;i<6;++i)p[28+i]=b->bssid[i];
    p[34]=(unsigned char)b->rate_count;
    for(unsigned i=0;i<b->rate_count;++i)put32(p+36+4*i,b->rates[i]);
    p[96]=(unsigned char)b->ssid_bytes;for(unsigned i=0;i<b->ssid_bytes;++i)p[97+i]=b->ssid[i];
    put16(p+138,b->ie_bytes);for(unsigned i=0;i<b->ie_bytes;++i)p[140+i]=b->ies[i];
    *used=LK_WIFI_SCAN_IOS_BYTES;return 0;
}
