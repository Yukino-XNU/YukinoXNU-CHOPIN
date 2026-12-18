/* SPDX-License-Identifier: GPL-2.0-only
 * MT6639 unified CHIP_CONFIG/NIC_CAPABILITY wire protocol from pinned gen4m.
 * Query only: no guessed MAC, calibration, channel or association state.
 */
#include <lk/wifi_runtime.h>
static unsigned u16(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
static void put(unsigned char *p,lk_u32 v){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static unsigned get(const unsigned char *p){return u16(p)|(unsigned)u16(p+2)<<16;}
static int command(void *bytes,unsigned capacity,unsigned seq,unsigned cid,unsigned *used)
{
    if(!bytes || !used || capacity<64 || seq>255)return -1;
    unsigned char *p=bytes;for(unsigned i=0;i<64;++i)p[i]=0;
    put(p,64U|(2U<<23));put(p+4,1U<<14);
    p[32]=32;p[34]=(unsigned char)cid;p[37]=0xa0;p[39]=(unsigned char)seq;p[43]=7;
    p[54]=12;*used=64;return 0;
}
int lk_wifi_basic_config_packet(void *bytes,unsigned capacity,unsigned seq,unsigned *used)
{
    /* Shipping WSYS tag3: checksum offloads disabled until implemented. */
    int e=command(bytes,capacity,seq,0x0b,used);if(!e)((unsigned char *)bytes)[52]=3;return e;
}
int lk_wifi_calibration_packet(void *bytes,unsigned capacity,unsigned seq,unsigned *used)
{
    if(!bytes || !used || capacity<LK_WIFI_CALIBRATION_BYTES || seq>255)return -1;
    unsigned char *p=bytes;for(unsigned i=0;i<LK_WIFI_CALIBRATION_BYTES;++i)p[i]=0;
    /* nicUniCmdEfuseBufferMode: CID2d, four reserved bytes, tag2 of
     * sizeof(UNI_CMD_EFUSE_BUFFER_MODE)=8+1024. Source0=eFuse,
     * whole-content format1, count0. The fixed tail is required even
     * without an external EEPROM bin. This resumes START_DELAY_CALIBRATION. */
    put(p,LK_WIFI_CALIBRATION_BYTES|(2U<<23));put(p+4,1U<<14);
    p[32]=28;p[33]=4;p[34]=0x2d;p[37]=0xa0;p[39]=(unsigned char)seq;p[43]=7;
    p[52]=2;p[54]=8;p[55]=4;p[57]=1;*used=LK_WIFI_CALIBRATION_BYTES;return 0;
}
int lk_wifi_device_packet(void *bytes,unsigned capacity,unsigned seq,const unsigned char *mac,unsigned active,unsigned *used)
{
    if(!mac || active>1 || (mac[0]&1))return -1;
    unsigned any=0;for(unsigned i=0;i<6;++i)any|=mac[i];if(!any)return -1;
    int e=command(bytes,capacity,seq,1,used);if(e)return e;
    unsigned char *p=bytes;p[49]=0xff;p[56]=(unsigned char)active;
    /* OwnMAC0 / Connac3x BAND_AUTO=ff / MLD link0. */
    for(unsigned i=0;i<6;++i)p[58+i]=mac[i];
    return 0;
}
static int packet(void *bytes,unsigned capacity,unsigned size,unsigned cid,unsigned seq,unsigned *used)
{
    if(!bytes || !used || capacity<size || seq>255)return -1;
    unsigned char *p=bytes;for(unsigned i=0;i<size;++i)p[i]=0;
    put(p,size|(2U<<23));put(p+4,1U<<14);p[32]=(unsigned char)(size-32);p[33]=(unsigned char)((size-32)>>8);
    p[34]=(unsigned char)cid;p[37]=0xa0;p[39]=(unsigned char)seq;p[43]=7;*used=size;return 0;
}
int lk_wifi_domain_packet(void *bytes,unsigned capacity,unsigned seq,const unsigned char *country,unsigned *used)
{
    if(!country)return -1;
    unsigned a=country[0],b=country[1];
    if(!a && !b)a=b='0';
    if(!((a>='A' && a<='Z' && b>='A' && b<='Z') || (a=='0' && b=='0')))return -1;
    int e=packet(bytes,capacity,152,0x15,seq,used);if(e)return e;
    unsigned char *p=bytes;p[48]=(unsigned char)a;p[49]=(unsigned char)b;
    /* Shipping V2 active-channel list, deliberately limited to our legacy
     * 2.4GHz/20MHz implementation: no DFS, 5GHz, 6GHz or TX-power override.
     * Country is the unit's factory NVRAM alpha2 (little-endian V2 ABI). */
    p[52]=p[53]=p[54]=1;p[56]=2;p[58]=96;p[60]=11;
    for(unsigned i=0;i<11;++i)p[64+8*i]=(unsigned char)(i+1);
    return 0;
}
int lk_wifi_rx_filter_packet(void *bytes,unsigned capacity,unsigned seq,unsigned *used)
{
    int e=packet(bytes,capacity,60,8,seq,used);if(e)return e;
    unsigned char *p=bytes;p[48]=254;p[52]=2;p[54]=8;
    /* wlan_oid.h: DIRECTED1 | ALL_MULTICAST4 | BROADCAST8. No promiscuous
     * mode. BAND_ALL=fe in the UNI ABI (not legacy enum's numeric value). */
    put(p+56,13);return 0;
}
int lk_wifi_bss_packet(void *bytes,unsigned capacity,unsigned seq,const unsigned char *mac,unsigned active,unsigned *used)
{
    if(!mac || active>1 || (mac[0]&1))return -1;
    unsigned any=0;for(unsigned i=0;i<6;++i)any|=mac[i];if(!any)return -1;
    int e=packet(bytes,capacity,100,2,seq,used);if(e)return e;
    unsigned char *p=bytes,*t=p+52;t[2]=32;t[4]=(unsigned char)active;t[7]=255;
    put(t+8,0x10001);t[12]=1;t[20]=1;t[22]=100;t[24]=1;t[25]=6;t[26]=254;t[28]=1;
    /* OwnMAC0 and BSS0 both use link index0. The MLD *group* is NONE=ff;
     * it is a different field and must not replace ucMldLinkIdx. */
    t=p+84;t[0]=0x1a;t[2]=16;t[4]=255;
    for(unsigned i=0;i<6;++i)t[6+i]=mac[i];
    t[12]=t[13]=255;
    return 0;
}
int lk_wifi_command_result(const void *bytes,unsigned size,unsigned cid,unsigned seq,lk_u32 *status)
{
    if(!bytes || !status || size!=20 || cid>65535 || seq>255)return -1;
    const unsigned char *p=bytes;
    if(u16(p)!=size || !lk_wifi_runtime_event_type(u16(p+2)) || p[4]!=1 || p[5]!=seq ||
       !(p[6]&2) || (p[6]&4) || u16(p+12)!=cid)return -4;
    *status=get(p+16);return 0;
}
int lk_wifi_capability_packet(void *bytes,unsigned capacity,unsigned seq,unsigned *used)
{
    if(!bytes || !used || capacity<56 || seq>255)return -1;
    unsigned char *p=bytes;for(unsigned i=0;i<56;++i)p[i]=0;
    put(p,56U|(2U<<23));put(p+4,1U<<14);
    p[32]=24;p[34]=0x0e;p[37]=0xa0;p[39]=(unsigned char)seq;p[43]=2;
    /* Four fixed reserved bytes, then NIC_CAPABILITY tag3 of total length4. */
    p[52]=3;p[54]=4;*used=56;return 0;
}
int lk_wifi_capability_result(const void *bytes,unsigned size,struct lk_wifi_capability *out)
{
    if(!bytes || !out || size<16 || size>LK_WIFI_RUNTIME_EVENT_MAX)return -1;
    const unsigned char *p=bytes;
    if(u16(p)!=size || !lk_wifi_runtime_event_type(u16(p+2)) || p[4]!=0x43 || !(p[6]&2))return -4;
    unsigned count=u16(p+12),at=16;if(!count || count>256 || count>(size-at)/4)return -5;
    struct lk_wifi_capability c={.tags=count,.sequence=p[5],.unsolicited=!!(p[6]&4)};
    for(unsigned i=0;i<count;++i){
        if(size-at<4)return -5;
        unsigned tag=u16(p+at),n=u16(p+at+2);if(n<4 || n>size-at)return -5;
        const unsigned char *b=p+at+4;unsigned bytes=n-4,bit=0;
        if(tag>=5 && tag<=8){bit=1U<<tag;if(c.known&bit)return -5;c.known|=bit;}
        if(tag==5){if(bytes<4)return -5;c.product=u16(b);c.eco=b[2];}
        else if(tag==6){if(bytes<24)return -5;c.fw_version=u16(b);c.fw_build=u16(b+2);}
        else if(tag==7){
            if(bytes<6)return -5;
            unsigned any=0;
            for(unsigned j=0;j<6;++j){c.mac[j]=b[j];any|=b[j];}
            c.mac_valid=any && !(b[0]&1);
        }else if(tag==8){
            if(bytes<12)return -5;
            c.ht=b[0];c.vht=b[1];c.band5=b[2];c.bandwidth=b[3];c.nss=b[4];c.he=b[11];
            if(bytes>=13)c.eht=b[12];
            if(!c.nss || c.nss>4 || c.bandwidth>5)return -5;
        }
        at+=n;
    }
    if(size-at>3)return -5;
    while(at<size)if(p[at++])return -5;
    *out=c;return 0;
}
