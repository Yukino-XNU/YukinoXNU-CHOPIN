/* SPDX-License-Identifier: GPL-2.0-only
 * MediaTek Connac formats from MiCode corot-t-oss fw_dl.h/fw_dl.c.
 * Copyright (c) 2016 MediaTek Inc.; bounded portable decoding for YukinoXNU.
 */
#include <lk/wifi.h>
static lk_u32 le(const unsigned char *p)
{return (lk_u32)p[0]|(lk_u32)p[1]<<8|(lk_u32)p[2]<<16|(lk_u32)p[3]<<24;}
static lk_u32 be(const unsigned char *p)
{return (lk_u32)p[3]|(lk_u32)p[2]<<8|(lk_u32)p[1]<<16|(lk_u32)p[0]<<24;}
int lk_wifi_connac_image(const void *bytes,lk_u64 length,struct lk_wifi_image *out)
{
    if(!bytes || !out || length<36 || length>0xffffffffU)return -1;
    const unsigned char *p=bytes,*common=p+length-36;
    unsigned n=common[2];
    /* corot MT6639_1u_1 uses format 2 with the same 40-byte region records. */
    if(!n || n>LK_WIFI_MAX_REGIONS || common[3]>2 || length<36+40*n)return -1;
    lk_u64 tail=length-36-40*n,offset=0;
    struct lk_wifi_image image={.count=n,.chip=common[0],.eco=common[1],.format=common[3]};
    for(unsigned i=0;i<n;++i){
        const unsigned char *r=p+tail+40*i;
        lk_u32 address=le(r+16),size=le(r+20);unsigned flags=r[24];
        if((!size && !(flags&0x40)) || size>tail-offset ||
           (lk_u64)address+size>0x100000000ULL)return -1;
        image.regions[i]=(struct lk_wifi_region){address,(lk_u32)offset,size,flags,0};
        offset+=size;
    }
    /* Extra bytes require the vendor release-info flag. They are metadata,
     * never appended to the last DMA transfer as executable firmware. */
    if(offset!=tail && !common[4])return -1;
    *out=image;return 0;
}
int lk_wifi_connac_patch(const void *bytes,lk_u64 length,struct lk_wifi_image *out)
{
    if(!bytes || !out || length<96 || length>0xffffffffU)return -1;
    const unsigned char *p=bytes;
    /* V2's all-ones magic is endian independent; V1 needs a different path. */
    if(le(p+24)!=0xffffffffU)return -1;
    unsigned n=be(p+32+12);
    if(!n || n>LK_WIFI_MAX_REGIONS || length<96+64*n)return -1;
    struct lk_wifi_image image={.format=2};
    for(unsigned i=0;i<n;++i){
        const unsigned char *s=p+96+64*i;
        if((be(s)&0xffff)!=2)continue;
        lk_u32 offset=be(s+4),section=be(s+8),address=be(s+12),size=be(s+16);
        if(!size || size>section || offset<96+64*n || offset>length ||
           section>length-offset || (lk_u64)address+size>0x100000000ULL)return -1;
        image.regions[image.count++]=(struct lk_wifi_region){address,offset,size,0,be(s+20)};
    }
    if(!image.count)return -1;
    *out=image;return 0;
}
