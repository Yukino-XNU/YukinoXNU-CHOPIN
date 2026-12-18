/* SPDX-License-Identifier: MIT */
#include <lk/wifi.h>
static lk_u32 le(const unsigned char *p)
{return (lk_u32)p[0]|(lk_u32)p[1]<<8|(lk_u32)p[2]<<16|(lk_u32)p[3]<<24;}
static lk_u32 crc(const unsigned char *p,lk_u32 n)
{
    lk_u32 v=~0U;
    while(n--){v^=*p++;for(unsigned b=0;b<8;++b)v=(v>>1)^(0xedb88320U&-(v&1));}
    return ~v;
}
int lk_wifi_bundle_open(const void *bytes,lk_u64 length,struct lk_wifi_bundle *out)
{
    const unsigned char *p=bytes;const char magic[]="YUKWIFI1";
    if(!bytes || !out || length<128 || length>8*1024*1024)return -1;
    for(unsigned i=0;i<8;++i)if(p[i]!=(unsigned char)magic[i])return -1;
    if(le(p+8)!=1 || le(p+12)!=5 || le(p+16)!=length)return -1;
    struct lk_wifi_bundle bundle={0};unsigned seen=0;lk_u32 starts[5],ends[5];
    for(unsigned i=0;i<5;++i){const unsigned char *r=p+32+i*16;
        unsigned type=le(r);lk_u32 offset=le(r+4),size=le(r+8),sum=le(r+12);
        if(!type || type>5 || (seen&(1U<<type)) || !size || offset<128 ||
           (offset&15) || offset>length || size>length-offset)return -1;
        for(unsigned j=0;j<i;++j)if(offset<ends[j] && offset+size>starts[j])return -1;
        if(crc(p+offset,size)!=sum)return -1;
        starts[i]=offset;ends[i]=offset+size;seen|=1U<<type;
        bundle.files[type-1]=(struct lk_wifi_file){p+offset,size};
    }
    *out=bundle;return 0;
}
