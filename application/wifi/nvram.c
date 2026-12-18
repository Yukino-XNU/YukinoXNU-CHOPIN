/* SPDX-License-Identifier: GPL-2.0-only
 * Wire layout from pinned MT6639 gen4m CFG_Wifi_File.h and
 * nicUniCmdNvramFragmentHandler, not a Linux driver ABI shim. */
#include <lk/wifi_nvram.h>
static unsigned u16(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
static void put(unsigned char *p,unsigned v){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
int lk_wifi_nvram_open(const void *data,unsigned size,struct lk_wifi_nvram *out)
{
    if(!data || !out || size<2048 || size>LK_WIFI_NVRAM_MAX)return -1;
    const unsigned char *p=data;
    struct lk_wifi_nvram n={.size=size,.version=u16(p),.peer_version=u16(p+2)};
    if(n.version==65535 || n.peer_version==65535 || p[4]&1)return -4;
    unsigned any=0,example=1;
    const unsigned char vendor_template[6]={0,8,0x22,0,0,0};
    for(unsigned i=0;i<6;++i){n.mac[i]=p[4+i];any|=n.mac[i];if(n.mac[i]!=vendor_template[i])example=0;}
    if(!any || example)return -4;
    for(unsigned i=0;i<2;++i){n.country[i]=p[10+i];
        if(n.country[i] && n.country[i]!='0' && (n.country[i]<'A' || n.country[i]>'Z'))return -5;}
    /* The first tag carries three-byte NVRAM control, per shipping header. */
    if(p[256] || u16(p+257)<3 || p[259]>1)return -5;
    n.enabled=p[259];n.declared_size=u16(p+260);
    if(n.declared_size>size)return -5;
    unsigned at=256;unsigned char seen[256]={0};
    while(at<=size-3){
        unsigned tag=p[at],length=u16(p+at+1);
        if(!tag && !length){n.used=at;break;}
        unsigned prefix=at==256 ? 256:0;
        if(seen[tag] || length>size-at-3 || length+3+prefix>LK_WIFI_NVRAM_FRAGMENT)return -5;
        seen[tag]=1;++n.tags;at+=3+length;
    }
    if(!n.used || n.tags<1)return -5;
    *out=n;return 0;
}
int lk_wifi_nvram_packet(const void *data,unsigned size,unsigned index,unsigned seq,
                         void *output,unsigned capacity,unsigned *used)
{
    struct lk_wifi_nvram n;
    if(!output || !used || capacity<1556 || seq>255 || lk_wifi_nvram_open(data,size,&n) || index>=n.tags)return -1;
    const unsigned char *p=data;unsigned at=256,start=0;
    for(unsigned i=0;i<index;++i){at+=3+u16(p+at+1);start=at;}
    unsigned length=at+3+u16(p+at+1)-start;
    unsigned char *o=output;for(unsigned i=0;i<1556;++i)o[i]=0;
    put(o,1556U|(2U<<23));put(o+4,1U<<14);
    o[32]=0xf4;o[33]=5; /* 16-byte unified header + fixed4 + tag1504. */
    o[34]=0x2e;o[37]=0xa0;o[39]=(unsigned char)seq;o[43]=6; /* UNI bit1 + SET bit2, no ACK */
    o[54]=0xe0;o[55]=5; /* fragment tag0, length1504. */
    for(unsigned i=0;i<length;++i)o[56+i]=p[start+i];
    *used=1556;return 0;
}
