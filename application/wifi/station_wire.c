/* SPDX-License-Identifier: GPL-2.0-only
 * MT6639 gen4m UNI/Connac3x wire fields. See wifi-reference.json for the
 * immutable MediaTek source; no Linux kernel ABI is exposed to XNU. */
#include <lk/wifi_station.h>
#include <lk/wifi_ios.h>
#include <string.h>
static unsigned le16(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
static unsigned le32(const unsigned char *p){return le16(p)|le16(p+2)<<16;}
static void p16(unsigned char *p,unsigned v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);}
static void p32(unsigned char *p,unsigned v){p16(p,v);p16(p+2,v>>16);}
void lk_wifi_secret_clear(void *p,unsigned n){volatile unsigned char *v=p;while(n--)*v++=0;}
int lk_wifi_ios_join(const void *data,unsigned bytes,struct lk_wifi_join *j)
{
    if(!data || !j || bytes!=LK_WIFI_ASSOC_BYTES)return 22;
    const unsigned char *p=data;
    unsigned ssid=le32(p+12),auth=le16(p+8),rsn=le16(p+204);
    if(le32(p)!=1 || !ssid || ssid>32 || (le16(p+4)!=2 && le16(p+4)!=3) ||
       le16(p+6)!=1 || (auth!=0 && auth!=8) || rsn>LK_WIFI_RSN_MAX)return 45;
    struct lk_wifi_join out={.ssid_bytes=ssid,.auth_upper=auth,.rsn_bytes=rsn};
    memcpy(out.ssid,p+16,ssid);memcpy(out.bssid,p+48,6);memcpy(out.rsn,p+206,rsn);
    if(auth){
        /* apple80211_key at56: PMK cipher6, length32, inline key at16. */
        if(le32(p+56)!=1 || !rsn)return 45;
        if(le32(p+60)==32 && le32(p+64)==6)memcpy(out.pmk,p+72,32);
        /* iOS's password cipher10 additionally carries its derived PMK at
         *472; __performAssociation stores PMK length32 at468 (not desktop ABI). */
        else if(le32(p+64)==10 && le32(p+60)>=8 && le32(p+60)<=63 && le32(p+468)==32)
            memcpy(out.pmk,p+472,32);
        else return 45;
        out.pmk_bytes=32;
    }else if(rsn || le32(p+60))return 45;
    *j=out;lk_wifi_secret_clear(&out,sizeof(out));return 0;
}
int lk_wifi_station_ios_get(const struct lk_wifi_station_status *s,unsigned type,void *output,unsigned cap,unsigned *used)
{
    if(!s || !output || !used)return 22;
    unsigned n=0,state=s->phase==LK_WIFI_STA_RUN ? 4:s->phase==LK_WIFI_STA_AUTH ? 2:
        s->phase>=LK_WIFI_STA_ASSOC && s->phase<=LK_WIFI_STA_INSTALL ? 3:0;
    switch(type){
    case 1:n=40;break;case 2:n=12;break;case 4:n=16;break;case 8:n=24;break;case 9:n=10;break;
    case 13:case 21:case 50:n=8;break;case 16:case 17:n=52;break;
    case 156:n=32;break;default:return 45;
    }
    if(cap<n)return 22;
    if(!state && type!=13 && type!=21 && type!=50 && type!=156)return 6;
    unsigned char *p=output;memset(p,0,n);p32(p,1);
    if(type==1){p32(p+4,s->ssid_bytes);memcpy(p+8,s->ssid,s->ssid_bytes);}
    if(type==2){p32(p+4,1);p32(p+8,s->auth_upper);}
    if(type==4){p32(p+4,1);p32(p+8,s->channel);p32(p+12,10);}
    if(type==8)p32(p+4,1); /* Rate is unknown until real TX status is decoded. */
    if(type==9)memcpy(p+4,s->bssid,6);
    if(type==13)p32(p+4,state);
    if(type==21)p32(p+4,s->result);
    if(type==50)p32(p+4,s->result==1 ? 0:s->result ? 1:0xffff);
    if(type==16 || type==17){p32(p+4,1);p32(p+12,type==16 ? (unsigned)s->rssi:(unsigned)-95);p32(p+28,le32(p+12));}
    if(type==156)return lk_wifi_station_link_event(s,output,cap,used);
    *used=n;return 0;
}
int lk_wifi_station_link_event(const struct lk_wifi_station_status *s,void *out,unsigned cap,unsigned *used)
{
    if(!s || !out || !used || cap<32)return 22;
    unsigned char *p=out;memset(p,0,32);p[0]=s->phase!=LK_WIFI_STA_RUN;
    p32(p+4,(unsigned)s->rssi);
    /* __dispatchLinkChangedEvent reads signed byte0, RSSI4, SNR/NF8/10,
     * voluntary16, reason20 and trailing fields24..31. Unknown metrics stay
     * zero. This is not the shorter desktop GET156 layout. */
    if(p[0]){p[16]=s->voluntary!=0;p32(p+20,2);}
    *used=32;return 0;
}
int lk_wifi_ios_query(const struct lk_wifi_ios_state *state,const struct lk_wifi_station_status *station,
                      unsigned type,void *output,unsigned capacity,unsigned *used)
{
    switch(type){
    case 12:case 15:case 19:case 27:case 51:
        return lk_wifi_ios_get(state,type,output,capacity,used);
    default:
        return lk_wifi_station_ios_get(station,type,output,capacity,used);
    }
}
static unsigned rates(const struct lk_wifi_bss *ap,int basic)
{
    static const unsigned char legacy[]={2,4,11,22,44,66,12,18,24,36,48,72,96,108};
    unsigned mask=0;
    for(unsigned at=0;at+2<=ap->ie_bytes;){
        unsigned id=ap->ies[at],n=ap->ies[at+1];at+=2;if(n>ap->ie_bytes-at)break;
        if(id==1 || id==50)for(unsigned i=0;i<n;++i)
            if(!basic || (ap->ies[at+i]&128))for(unsigned k=0;k<sizeof(legacy);++k)
                if((ap->ies[at+i]&127)==legacy[k])mask|=1U<<k;
        at+=n;
    }
    return mask;
}
static unsigned char *tag(unsigned char **p,unsigned id,unsigned n)
{unsigned char *t=*p;p16(t,id);p16(t+2,n);*p+=n;return t;}
int lk_wifi_station_command_packet(const struct lk_wifi_station *s,unsigned cmd,unsigned seq,void *output,unsigned cap,unsigned *used)
{
    if(!s || !output || !used || cap<256 || seq>255 || cmd>LK_WIFI_STA_BSS_IDLE)return -1;
    unsigned char *p=output;memset(p,0,256);unsigned char *at=p+52,*t;unsigned cid=2,option=7;
    if(cmd==LK_WIFI_STA_BSS || cmd==LK_WIFI_STA_CONNECTED || cmd==LK_WIFI_STA_PORT_OPEN || cmd==LK_WIFI_STA_BSS_IDLE){
        int idle=cmd==LK_WIFI_STA_BSS_IDLE;if(idle)option=6;
        /* Keep BSS0 active but disconnected for subsequent scans. Turning it
         * off here left DEVINFO active and the next scan with no active BSS. */
        t=tag(&at,0,32);t[4]=1;t[7]=255;p32(t+8,0x10001);
        /* BSS uses ENUM_PARAM_MEDIA_STATE, NOT the peer/WTBL port state.
         * Vendor nicUniCmdBssInfoTagBasic copies bss->eConnectionState:
         * MEDIA_STATE_CONNECTED=0, DISCONNECTED=1. STATE_PORT_SECURE=2
         * belongs to STAREC and means roaming-disconnect in this BSS ABI. */
        t[12]=(cmd==LK_WIFI_STA_CONNECTED || cmd==LK_WIFI_STA_PORT_OPEN) ? 0:1;
        if(!idle){memcpy(t+14,s->ap.bssid,6);}p16(t+20,LK_WIFI_WLAN_BMC);p16(t+22,s->ap.interval);t[24]=1;t[25]=6;
        /* cnm_mem.h: STA_REC_INDEX_NOT_FOUND is 0xfe, not WLAN_IDX_INVALID. */
        p16(t+26,(idle || cmd==LK_WIFI_STA_BSS) ? 254:LK_WIFI_WLAN_AP);p16(t+28,1);
        /* Link0 must match DEVINFO activation. ff is MLD_GROUP_NONE in
         * the separate MLD tag, not a valid substitute for this link. */
        t=tag(&at,2,16);t[4]=(unsigned char)s->ap.channel;t[8]=t[9]=1;t[12]=1;
        t=tag(&at,0x0b,16);p16(t+4,rates(&s->ap,0));p16(t+6,rates(&s->ap,1));
        t=tag(&at,0x10,8);t[4]=!idle && s->join.auth_upper ? 7:0;t[5]=!idle && s->join.auth_upper ? 6:1;
        t=tag(&at,0x1a,16);t[4]=255;t[5]=0;memcpy(t+6,s->mac,6);t[12]=t[13]=255;
    }else if(cmd==LK_WIFI_STA_CH_REQUEST || cmd==LK_WIFI_STA_CH_RELEASE){
        /* Request the ordinary UNI CMD_RESULT as well as the asynchronous
         * grant. DMA consumption alone cannot tell rejection from silence.
         * Release stays fire-and-forget, matching vendor CNM abort. */
        cid=0x27;option=cmd==LK_WIFI_STA_CH_REQUEST ? 7:6;
        t=tag(&at,cmd==LK_WIFI_STA_CH_REQUEST ? 0:1,cmd==LK_WIFI_STA_CH_REQUEST ? 24:12);
        t[5]=(unsigned char)s->token;
        if(cmd==LK_WIFI_STA_CH_REQUEST){t[6]=(unsigned char)s->ap.channel;t[8]=1;p32(t+16,5000);t[20]=255;}
        else t[6]=255;
    }else if(cmd==LK_WIFI_STA_PAIRWISE_KEY || cmd==LK_WIFI_STA_GROUP_KEY){
        cid=3;at=p+56;p[49]=cmd==LK_WIFI_STA_GROUP_KEY ? LK_WIFI_WLAN_BMC:LK_WIFI_WLAN_AP;
        t=tag(&at,0x27,68);t[4]=1;t[5]=cmd==LK_WIFI_STA_PAIRWISE_KEY;t[6]=t[5];
        memcpy(t+8,s->ap.bssid,6);t[15]=4;t[16]=(unsigned char)(t[5] ? 0:s->gtk_index);t[17]=16;t[18]=p[49];
        memcpy(t+20,t[5] ? s->ptk+32:s->gtk,16);if(!t[5])memcpy(t+52,s->rsc,6);
    }else if(cmd==LK_WIFI_STA_PEER_REMOVE){
        cid=3;option=6;at=p+56;p[49]=LK_WIFI_WLAN_AP;t=tag(&at,0x25,8);t[4]=0;
    }else if(cmd==LK_WIFI_STA_PEER || cmd==LK_WIFI_STA_PEER_AUTH || cmd==LK_WIFI_STA_PEER_ASSOC){
        cid=3;at=p+56;p[49]=LK_WIFI_WLAN_AP;
        t=tag(&at,0,20);p32(t+4,0x10002);t[8]=cmd!=LK_WIFI_STA_PEER_REMOVE;
        p16(t+10,s->status.aid);memcpy(t+12,s->ap.bssid,6);p16(t+18,3);
        t=tag(&at,7,16);t[4]=cmd==LK_WIFI_STA_PEER_ASSOC ? 3:cmd==LK_WIFI_STA_PEER_AUTH ? 2:1;
        t=tag(&at,0x15,12);p16(t+4,rates(&s->ap,1));t[6]=3;t[9]=(unsigned char)(s->ap.rssi<=-110 ? 0:s->ap.rssi>=0 ? 220:2*(s->ap.rssi+110));
        t=tag(&at,1,16);p16(t+4,rates(&s->ap,0));
    }else return -1; /* No speculative RX-filter register programming. */
    unsigned n=(unsigned)(at-p);p32(p,n|(2U<<23));p32(p+4,1U<<14);p16(p+32,n-32);
    p16(p+34,cid);p[37]=0xa0;p[39]=(unsigned char)seq;p[43]=(unsigned char)option;*used=n;return 0;
}
int lk_wifi_station_tx_packet(const void *frame,unsigned bytes,int management,int protected,void *output,unsigned cap,unsigned *used)
{
    if(!frame || !output || !used || bytes<(management ? 24U:14U) || bytes>LK_WIFI_STATION_FRAME || cap<bytes+32)return -1;
    const unsigned char *f=frame;unsigned char *p=output;memset(p,0,32);
    /* auth/assoc set MGNT_2_CMD_QUE in shipping gen4m: MCU Q0, not ordinary
     * management Q1. Q1 can wait behind the not-yet-connected station port.
     * The PCIe command ring remains ring15; this is the TXD's MCU queue. */
    p32(p,(bytes+32)|((management ? 20U:14U)<<16)|(2U<<23));
    p32(p+4,LK_WIFI_WLAN_AP|(management ? (2U<<14)|(12U<<16)|(1U<<31):1U<<20));
    p32(p+8,management ? (f[0]>>4)|(1U<<9):2U<<4);
    p32(p+12,(30U<<11)|(protected ? 2:0));
    /* Ask for the same MCU TX_DONE used by saaFsmRunEventTxDone. 32..127
     * is valid in both the unified and split management PID pools. */
    if(management)p32(p+20,(32U+((le16(f+22)>>4)%96))|(1U<<9));
    else p32(p+20,1); /* Command-data also requires a non-reserved PID. */
    p32(p+24,(1U<<4)|(1U<<2)|(1U<<28)|(management ? (1U<<3)|(8U<<22):0));
    memcpy(p+32,f,bytes);*used=bytes+32;return 0;
}
int lk_wifi_station_rx_packet(const void *data,unsigned size,struct lk_wifi_rx_packet *out)
{
    if(!data || !out || size<32 || size>4096)return -1;
    const unsigned char *p=data;unsigned d0=le32(p),d1=le32(p+4),d2=le32(p+8),d3=le32(p+12);
    unsigned bytes=d0&65535,kind=d0>>27;
    if(bytes<32 || bytes>size || size-bytes>3 || (kind!=2 && ((d0>>16)&0x380f)!=0x3801))return -1;
    /* nic_rxd_v3_sanity_check rejects FCS/ICV/MIC/de-AMSDU failures for
     * management too. CLM and LLC translation status are not unconditional
     * integrity failures: raw, unprotected management has no Ethernet LLC
     * header or cipher length to validate. Keep data/encrypted RX strict. */
    if((d1&0x06000000U) || (d2&0x09800000U) || (d3&(1U<<24)))return -2;
    struct lk_wifi_rx_packet r={.ethernet=!!(d2&128),.cipher=d2>>16&31,.wlan=d1&4095,.tid=(le32(p+16)>>3)&15,
        .channel=d3>>8&255,.rssi=-127};
    unsigned g=d1>>16&31,at=32;
    static const unsigned char order[]={8,1,2,4,16},length[]={16,16,16,16,96};
    for(unsigned i=0;i<5;++i)if(g&order[i]){
        if(length[i]>bytes-at)return -1;
        if(order[i]==1){r.pn_valid=1;for(unsigned j=0;j<6;++j)r.pn|=(lk_u64)p[at+j]<<(8*j);}
        if(order[i]==4){unsigned a=p[at+12],b=p[at+13],rcpi=a<=220 ? a:255;
            if(b<=220 && (rcpi==255 || b>rcpi))rcpi=b;
            if(rcpi<=220)r.rssi=(int)rcpi/2-110;}
        at+=length[i];
    }
    unsigned off=(d2>>13&7)*2;if(off>bytes-at)return -1;at+=off;
    r.data=p+at;r.bytes=bytes-at;if(r.bytes<(r.ethernet ? 14U:24U))return -1;
    unsigned fc=le16(r.data);
    int plain_management=!r.ethernet && !r.cipher && !(fc&0x470f) && !(le16(r.data+22)&15);
    if(((d1&(1U<<24)) || (d2&(1U<<25))) && !plain_management)return -3;
    r.management_status=plain_management && !!((d1&(1U<<24)) || (d2&(1U<<25)));
    *out=r;return 0;
}
