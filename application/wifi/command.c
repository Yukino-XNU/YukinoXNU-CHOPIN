/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2016-2023 MediaTek Inc.
 * Connac3 init TXD and firmware flow from cmm_asic_connac3x.c/fw_dl.c.
 * Portable checked wire operations; the caller supplies a real DMA transport.
 */
#include <lk/wifi_runtime.h>
static unsigned le16(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
static void le32(unsigned char *p,lk_u32 v){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
int lk_wifi_init_packet(void *output,unsigned capacity,unsigned cid,unsigned seq,const void *payload,unsigned size,unsigned *used)
{
    if(!output || !used || cid>255 || seq>255 || size>LK_WIFI_SCATTER_SIZE ||
       (size && !payload))return -1;
    /* Shipping Connac3 PCIe ring16 consumes raw scatter bytes. The vendor's
     * asicConnac3xFillInitCmdTxd explicitly skips TXD for ucCID==0. */
    if(!cid){
        if(!size || capacity<size)return -1;
        for(unsigned i=0;i<size;++i)((unsigned char *)output)[i]=((const unsigned char *)payload)[i];
        *used=size;return 0;
    }
    if(capacity<64+size)return -1;
    unsigned char *p=output;for(unsigned i=0;i<64;++i)p[i]=0;
    le32(p,(64+size)|((cid ? 2U:3U)<<23));le32(p+4,1U<<14);
    p[32]=(unsigned char)(32+size);p[33]=(unsigned char)((32+size)>>8);
    p[36]=(unsigned char)cid;p[37]=0xa0;p[39]=(unsigned char)seq;
    const unsigned char *src=payload;for(unsigned i=0;i<size;++i)p[64+i]=src[i];
    *used=64+size;return 0;
}
int lk_wifi_init_result(const void *bytes,unsigned size,unsigned eid,unsigned seq,unsigned *status)
{
    if(!bytes || !status || eid>255 || seq>255 || size<9)return -1;
    const unsigned char *p=bytes;
    if(le16(p)!=size || !lk_wifi_event_type(le16(p+2)) || p[4]!=eid || p[5]!=seq)return -4;
    *status=p[8];return 0;
}
struct download {const struct lk_wifi_download_io *io;unsigned char *packet;unsigned capacity;struct lk_wifi_download *s;};
static int send(struct download *d,unsigned cid,const void *body,unsigned bytes,unsigned event)
{
    struct lk_wifi_download *s=d->s;unsigned seq=cid ? (s->sequence+1)&255:s->sequence,used=0,n=0;unsigned char response[64];
    int e=lk_wifi_init_packet(d->packet,d->capacity,cid,seq,body,bytes,&used);if(e)return e;
    s->sequence=seq;s->status=~0U;++s->commands;
    e=d->io->exchange(d->io->context,d->packet,used,event ? response:0,event ? sizeof(response):0,&n);
    if(e)return e;
    if(!event)return n ? -4:0;
    e=lk_wifi_init_result(response,n,event,seq,&s->status);if(e)return e;
    return 0;
}
static int checked(struct download *d,unsigned cid,const void *p,unsigned bytes,unsigned eid)
{int e=send(d,cid,p,bytes,eid);return e ? e:(d->s->status ? -7:0);}
static int mode(const struct lk_wifi_region *r,int patch,lk_u32 *out)
{
    lk_u32 m=0x80000000U;
    if(patch){
        if(r->security!=~0U){unsigned type=r->security>>24;
            if(type>2 || (type==1 && (r->security&255)>3))return -8;
            if(type)m|=9;
            if(type==1)m|=(r->security&3)<<1;
            if(type==2)m|=64;
        }
    }else{
        /* Compressed and EMI-targeted sections need separate transports. */
        if(r->features&0x88)return -8;
        if(r->features&1){m|=9|(r->features&6);if(r->features&16)m|=64;}
    }
    *out=m;return 0;
}
static int image(struct download *d,const struct lk_wifi_file *file,const struct lk_wifi_image *img,int patch)
{
    for(unsigned i=0;i<img->count;++i){const struct lk_wifi_region *r=&img->regions[i];
        if(!patch && (r->features&0x40))continue;
        lk_u32 data_mode;int e=mode(r,patch,&data_mode);if(e)return e;
        unsigned char config[12];le32(config,r->address);le32(config+4,r->size);le32(config+8,data_mode);
        e=checked(d,patch ? 5:1,config,12,1);if(e)return e;
        for(unsigned at=0;at<r->size;){unsigned n=r->size-at;if(n>LK_WIFI_SCATTER_SIZE)n=LK_WIFI_SCATTER_SIZE;
            e=send(d,0,(const unsigned char *)file->data+r->offset+at,n,0);if(e)return e;
            at+=n;d->s->bytes+=n;
        }
    }
    return 0;
}
int lk_wifi_download(const struct lk_wifi_download_io *io,const struct lk_wifi_bundle *bundle,void *workspace,unsigned capacity,struct lk_wifi_download *s)
{
    if(!io || !io->exchange || !io->ready || !io->delay_us || !bundle || !workspace || capacity<LK_WIFI_COMMAND_SIZE || !s ||
       (io->start_flags&~LK_WIFI_START_DELAY_CALIBRATION))return -1;
    if(bundle->files[0].size>8*1024*1024 || bundle->files[1].size>8*1024*1024)return -1;
    *s=(struct lk_wifi_download){.stage=1};struct lk_wifi_image ram,patch;
    if(lk_wifi_connac_image(bundle->files[0].data,bundle->files[0].size,&ram) ||
       lk_wifi_connac_patch(bundle->files[1].data,bundle->files[1].size,&patch))return -1;
    /* Preflight all regions before taking a semaphore or changing hardware. */
    for(unsigned i=0;i<patch.count;++i){lk_u32 m;if(mode(&patch.regions[i],1,&m))return -8;}
    for(unsigned i=0;i<ram.count;++i){const struct lk_wifi_region *r=&ram.regions[i];lk_u32 m;
        if(r->features&0x40)continue;
        if(mode(r,0,&m))return -8;
        if(r->features&0x20){if(s->entry || !r->address)return -8;s->entry=r->address;}
    }
    struct download d={io,workspace,capacity,s};unsigned char body[8]={1};int e=0;
    s->stage=2;
    for(unsigned retry=0;retry<50;++retry){e=send(&d,0x10,body,4,4);if(e)return e;
        if(s->status)break;
        io->delay_us(io->context,100000);
    }
    if(s->status!=1 && s->status!=2)return -3;
    if(s->status==1)s->patch_skipped=1;
    else{
        s->stage=3;e=image(&d,&bundle->files[1],&patch,1);if(e)return e;
        s->stage=4;body[0]=0;e=checked(&d,7,body,4,1);if(e)return e;
    }
    s->stage=5;e=image(&d,&bundle->files[0],&ram,0);if(e)return e;
    s->stage=6;e=checked(&d,4,0,0,3);if(e)return e;
    s->stage=7;le32(body,(s->entry ? 1U:0U)|io->start_flags);le32(body+4,s->entry);
    e=checked(&d,2,body,8,1);if(e)return e;
    s->stage=8;e=io->ready(io->context);if(e)return e;
    s->stage=9;return 0;
}
