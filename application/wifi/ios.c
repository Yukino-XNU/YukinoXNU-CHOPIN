/* Original bounded wire encoding. 20H392 IO80211 ioctl disassembly is the
 * authoritative request ABI; public Airport headers cross-check field IDs.
 * This control frontend reports INIT until real station association exists. */
#include <lk/wifi_ios.h>
#include <lk/wifi_station.h>
#include <string.h>
#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
static void put(unsigned char *p,unsigned n){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(n>>(8*i));}
static unsigned get(const unsigned char *p){return p[0]|(unsigned)p[1]<<8|(unsigned)p[2]<<16|(unsigned)p[3]<<24;}
int lk_wifi_ios_get(const struct lk_wifi_ios_state *s,unsigned type,void *output,unsigned capacity,unsigned *used)
{
    if(!s || !output || !used || capacity>LK_WIFI_IOS_DATA_MAX)return 22;
    unsigned n;
    switch(type){
    case 12:n=13;break; /* Actual iOS16 bind request: version + nine capability bytes. */
    case 13:case 15:n=8;break;
    case 19:n=24;break; /* version, num_radios, four power states */
    case 27:case 254:n=8+26*12;break; /* 2.4GHz (1..13) + 5GHz (36..64, 149..165) */
    case 51:n=8;break;
    case 106:n=16;break; /* APPLE80211_IOC_RSSI_BOUNDS: version, min, max, autojoin threshold */
    case 1:case 4:case 8:case 9:case 16:case 17:return 6; /* no associated station */
    default:return 45;
    }
    if(capacity<n)return 22;
    unsigned char *p=output;for(unsigned i=0;i<n;++i)p[i]=0;if(type!=12)put(p,1);
    if(type==15)put(p+4,1); /* station only */
    if(type==19){put(p+4,1);put(p+8,s->enabled!=0);}
    if(type==51){p[4]=s->country[0];p[5]=s->country[1];}
    if(type==106){put(p+4,(unsigned)-100);put(p+8,0);put(p+12,(unsigned)-85);}
    if(type==27 || type==254){
        static const unsigned char chs[26]={1,2,3,4,5,6,7,8,9,10,11,12,13,36,40,44,48,52,56,60,64,149,153,157,161,165};
        put(p+4,26);
        for(unsigned i=0;i<26;++i){put(p+8+i*12,1);put(p+12+i*12,chs[i]);put(p+16+i*12,chs[i]<=14?10U:18U);}
    }
    if(type==12 && s->station){p[0]|=(1U<<1)|(1U<<2)|(1U<<3);p[1]|=(1U<<5)|(1U<<6)|(1U<<7);} /* TKIP/AES/CCMP + WPA1/WPA2/WPA */
    *used=n;return 0;
}
int lk_wifi_ios_power(const void *input,unsigned size,unsigned *enabled)
{
    if(!input || !enabled || size!=24)return 22;
    const unsigned char *p=input;
    unsigned radios=get(p+4),power=get(p+8);
    if(get(p)!=1 || !radios || radios>4 || power>1)return 22;
    for(unsigned i=1;i<4;++i)if(get(p+8+i*4)!=(i<radios ? power:0))return 22;
    *enabled=get(p+8);return 0;
}
int lk_wifi_ios_scan(const void *input,unsigned size)
{
    if(!input || size!=LK_WIFI_IOS_SCAN_BYTES)return 22;
    const unsigned char *p=input;
    /* Original iOS16 __getScanData: common header and 400 channel slots,
     * followed by extended filters. Listen-only scans cannot probe hidden SSIDs. */
    if(get(p)!=1 || get(p+16)>32 || get(p+52)>4 || get(p+68)>400)return 22;
    for(unsigned i=0;i<get(p+68);++i){
        unsigned channel=get(p+72+i*12+4);
        if(!channel || channel>233)return 22;
    }
    return 0;
}
unsigned lk_wifi_ios_media_size(lk_u64 command)
{
    unsigned size=(unsigned)(command>>16)&0x1fff;
    unsigned low=(unsigned)command&0xffff;
    return command>>32 || (command&0xe0000000U)!=0xc0000000U ||
        (low!=0x6938 && low!=0x6948) || (size!=40 && size!=44 && size!=48) ? 0:size;
}
int lk_wifi_ios_media(void *request,unsigned size,lk_u64 *address,unsigned *copy_bytes)
{
    if(!request || !address || !copy_bytes || (size!=40 && size!=44 && size!=48))return 22;
    unsigned char *p=request;unsigned count=get(p+32);
    if(count>0x7fffffffU)return 22;
    unsigned offset=size==48 ? 40:36;
    lk_u64 pointer=get(p+offset);if(size!=40)pointer|=(lk_u64)get(p+offset+4)<<32;
    put(p+16,0x80);put(p+20,0);put(p+24,1);put(p+28,0x80);put(p+32,1);
    *address=pointer;*copy_bytes=pointer && count ? 4:0;return 0;
}

static unsigned le16_i(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
void lk_wifi_secret_clear(void *p,unsigned n){volatile unsigned char *v=p;while(n--)*v++=0;}
int lk_wifi_ios_join(const void *data,unsigned bytes,struct lk_wifi_join *j)
{
    if(!data || !j || bytes!=LK_WIFI_ASSOC_BYTES)return 22;
    const unsigned char *p=data;
    unsigned ssid=get(p+12),auth=le16_i(p+8),rsn=le16_i(p+204);
    if(get(p)!=1 || !ssid || ssid>32 || (le16_i(p+4)!=2 && le16_i(p+4)!=3) ||
       le16_i(p+6)!=1 || (auth!=0 && auth!=8) || rsn>LK_WIFI_RSN_MAX)return 45;
    struct lk_wifi_join out={.ssid_bytes=ssid,.auth_upper=auth,.rsn_bytes=rsn};
    memcpy(out.ssid,p+16,ssid);memcpy(out.bssid,p+48,6);memcpy(out.rsn,p+206,rsn);
    if(auth){
        if(get(p+56)!=1 || !rsn)return 45;
        if(get(p+60)==32 && get(p+64)==6)memcpy(out.pmk,p+72,32);
        else if(get(p+64)==10 && get(p+60)>=8 && get(p+60)<=63 && get(p+468)==32)memcpy(out.pmk,p+472,32);
        else return 45;
        out.pmk_bytes=32;
    }else if(rsn || get(p+60))return 45;
    *j=out;lk_wifi_secret_clear(&out,sizeof(out));return 0;
}
int lk_wifi_station_link_event(const struct lk_wifi_station_status *s,void *out,unsigned cap,unsigned *used)
{
    if(!s || !out || !used || cap<32)return 22;
    unsigned char *p=out;memset(p,0,32);p[0]=s->phase!=LK_WIFI_STA_RUN;
    put(p+4,(unsigned)s->rssi);
    if(p[0]){p[16]=s->voluntary!=0;put(p+20,2);}
    *used=32;return 0;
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
    unsigned char *p=output;memset(p,0,n);put(p,1);
    if(type==1){put(p+4,s->ssid_bytes);memcpy(p+8,s->ssid,s->ssid_bytes);}
    if(type==2){put(p+4,1);put(p+8,s->auth_upper);}
    if(type==4){put(p+4,1);put(p+8,s->channel);put(p+12,s->channel<=14?10U:18U);}
    if(type==8)put(p+4,1);
    if(type==9)memcpy(p+4,s->bssid,6);
    if(type==13)put(p+4,state);
    if(type==21)put(p+4,s->result);
    if(type==50)put(p+4,s->result==1 ? 0:s->result ? 1:0xffff);
    if(type==16 || type==17){put(p+4,1);put(p+12,type==16 ? (unsigned)s->rssi:(unsigned)-95);put(p+28,get(p+12));}
    if(type==156)return lk_wifi_station_link_event(s,output,cap,used);
    *used=n;return 0;
}
int lk_wifi_ios_query(const struct lk_wifi_ios_state *state,const struct lk_wifi_station_status *station,
                      unsigned type,void *output,unsigned capacity,unsigned *used)
{
    switch(type){
    case 12:case 15:case 19:case 27:case 51:case 106:case 254:
        return lk_wifi_ios_get(state,type,output,capacity,used);
    default:
        return lk_wifi_station_ios_get(station,type,output,capacity,used);
    }
}
#if defined(__clang__)
#pragma clang attribute pop
#endif
