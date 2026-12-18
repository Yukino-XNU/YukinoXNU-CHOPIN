/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2021 MediaTek Inc.
 * CFG byte enables and ATR layout from corot-t-oss pcie-mediatek-gen3.c.
 */
#include <lk/pcie.h>
static int valid(const struct lk_pcie_io *io,unsigned bus,unsigned fn,unsigned reg,unsigned size)
{
    if(!io || !io->read32 || !io->write32 || bus>1 || fn || reg>=4096 ||
       (size!=1 && size!=2 && size!=4) || reg%size || size>4096-reg)return -1;
    if(bus){lk_u32 link=io->read32(io->context,0x154);
        if(link==0xffffffffU || !(link&0x100))return -2;}
    return 0;
}
static void select(const struct lk_pcie_io *io,unsigned bus,unsigned reg,unsigned size)
{
    lk_u32 enable=((1U<<size)-1)<<(reg&3);
    io->write32(io->context,0x140,0x100000|(enable<<16)|(bus<<8));
}
int lk_mtk_pcie_cfg_read(const struct lk_pcie_io *io,unsigned bus,unsigned fn,unsigned reg,unsigned size,lk_u32 *out)
{
    if(!out || valid(io,bus,fn,reg,size))return -1;
    select(io,bus,reg,size);
    lk_u32 value=io->read32(io->context,0x1000+(reg&~3U));
    *out=(value>>((reg&3)*8))&(size==4 ? 0xffffffffU:(1U<<(size*8))-1);
    return 0;
}
int lk_mtk_pcie_cfg_write(const struct lk_pcie_io *io,unsigned bus,unsigned fn,unsigned reg,unsigned size,lk_u32 value)
{
    if(valid(io,bus,fn,reg,size))return -1;
    select(io,bus,reg,size);
    /* Hardware byte enables avoid RMW of adjacent W1C status bits. */
    io->write32(io->context,0x1000+(reg&~3U),value<<((reg&3)*8));
    return 0;
}
static int rd(const struct lk_pcie_io *io,unsigned reg,unsigned size,lk_u32 *v)
{return lk_mtk_pcie_cfg_read(io,1,0,reg,size,v);}
static int wr(const struct lk_pcie_io *io,unsigned reg,unsigned size,lk_u32 v)
{return lk_mtk_pcie_cfg_write(io,1,0,reg,size,v);}
int lk_mtk_pcie_endpoint(const struct lk_pcie_io *io,lk_u32 base,lk_u32 window,struct lk_pcie_endpoint *s)
{
    if(!s || !base || (base&0xfffff) || window<0x100000 ||
       (lk_u64)base+window>0x100000000ULL || valid(io,1,0,0,4))return -1;
    *s=(struct lk_pcie_endpoint){.stage=1};lk_u32 id,cl,header,command,lo,hi=0,mask,maskhi=0xffffffffU;
    lk_u32 old_window=0,old_root_command=0,old_atr[5]={0};int root_changed=0;
    if(rd(io,0,4,&id) || id==0xffffffffU || !(id&0xffff))return -2;
    s->vendor=id&0xffff;s->device=id>>16;
    if(rd(io,8,4,&cl) || rd(io,0xe,1,&header) || rd(io,4,2,&command))return -2;
    s->class_code=cl>>8;s->command=command;s->stage=2;
    if(s->vendor!=0x14c3 || (cl>>24)!=2 || (header&0x7f) || (command&4))return -3;
    if(rd(io,0x10,4,&lo) || (lo&1) || ((lo&6)!=0 && (lo&6)!=4))return -3;
    int wide=(lo&6)==4;
    if(wide && rd(io,0x14,4,&hi))return -2;
    s->bar_original=lo;s->bar_high=hi;s->stage=3;
    if(wr(io,4,2,command&~2U) || wr(io,0x10,4,0xffffffffU) ||
       (wide && wr(io,0x14,4,0xffffffffU)))goto restore;
    if(rd(io,0x10,4,&mask) || (wide && rd(io,0x14,4,&maskhi)))goto restore;
    /* Restore before validating. Never leave all-ones sizing values behind. */
    if(wr(io,0x10,4,lo) || (wide && wr(io,0x14,4,hi)))goto restore;
    lk_u64 decoded=(wide ? (lk_u64)maskhi<<32:0xffffffff00000000ULL)|(mask&~15U);
    lk_u64 bytes=~decoded+1;
    if(!bytes || bytes>window || bytes>0x10000000 || (bytes&(bytes-1)) || (base&(bytes-1)))goto restore;
    /* A bridge MEM window has 1MiB granularity; the ATR may be smaller. */
    lk_u32 end=base+(lk_u32)(bytes<0x100000 ? 0x100000:bytes)-1;
    if(lk_mtk_pcie_cfg_read(io,0,0,0x20,4,&old_window) ||
       lk_mtk_pcie_cfg_read(io,0,0,4,2,&old_root_command))goto restore;
    for(unsigned i=0;i<5;++i)old_atr[i]=io->read32(io->context,0x800+i*4);
    root_changed=1;
    if(lk_mtk_pcie_cfg_write(io,0,0,0x20,4,(end&0xfff00000)|((base>>16)&0xfff0)))goto restore;
    unsigned exponent=0;for(lk_u64 n=bytes;n>1;n>>=1)++exponent;
    /* Require a page-sized BAR; smaller BARs cannot cover this WLAN map. */
    if(exponent<12)goto restore;
    io->write32(io->context,0x800,base|((exponent-1)<<1)|1);
    io->write32(io->context,0x804,0);io->write32(io->context,0x808,base);
    io->write32(io->context,0x80c,0);io->write32(io->context,0x810,0);
    if(wr(io,0x10,4,base|(lo&15)) || (wide && wr(io,0x14,4,0)) ||
       lk_mtk_pcie_cfg_write(io,0,0,4,2,(old_root_command&~4U)|2) || wr(io,4,2,(command&~4U)|2))goto restore;
    lk_u32 check;
    if(rd(io,0x10,4,&check) || (check&~15U)!=base)goto restore;
    s->bar_address=base;s->bar_size=(lk_u32)bytes;s->stage=4;return 0;
restore:
    (void)wr(io,4,2,command&~2U);(void)wr(io,0x10,4,lo);
    if(wide)(void)wr(io,0x14,4,hi);
    (void)wr(io,4,2,command);
    if(root_changed){
        (void)lk_mtk_pcie_cfg_write(io,0,0,4,2,old_root_command&~2U);
        for(unsigned i=0;i<5;++i)io->write32(io->context,0x800+i*4,old_atr[i]);
        (void)lk_mtk_pcie_cfg_write(io,0,0,0x20,4,old_window);
        (void)lk_mtk_pcie_cfg_write(io,0,0,4,2,old_root_command);
    }
    return -4;
}

int lk_mtk_pcie_bus_master(const struct lk_pcie_io *io,int enable)
{
    lk_u32 command,root,cap;int error=-2;
    if((enable!=0 && enable!=1) || valid(io,1,0,0,4))return -1;
    if(!enable){
        /* Revoke the endpoint before touching its upstream bridge. */
        if(rd(io,4,2,&command) || wr(io,4,2,(command&~4U)|0x400))return -2;
        if(lk_mtk_pcie_cfg_read(io,0,0,4,2,&root) ||
           lk_mtk_pcie_cfg_write(io,0,0,4,2,(root&~4U)|0x400))return -2;
        if(rd(io,4,2,&command) || lk_mtk_pcie_cfg_read(io,0,0,4,2,&root) || ((command|root)&4))return -2;
        return 0;
    }
    if(rd(io,4,2,&command) || lk_mtk_pcie_cfg_read(io,0,0,4,2,&root) || rd(io,0x34,1,&cap))return -2;
    lk_u64 seen=0;
    for(unsigned n=0;cap && n<48;++n){
        if(cap<0x40 || cap>0xfc || (cap&3) || (seen&(1ULL<<(cap/4))))goto revoke;
        seen|=1ULL<<(cap/4);lk_u32 header,control;
        if(rd(io,cap,2,&header))goto revoke;
        if((header&255)==5 || (header&255)==0x11){
            if(rd(io,cap+2,2,&control))goto revoke;
            control=(header&255)==5 ? control&~1U:(control&~0x8000U)|0x4000U;
            if(wr(io,cap+2,2,control))goto revoke;
            lk_u32 check;if(rd(io,cap+2,2,&check) || check!=control)goto revoke;
        }
        cap=(header>>8)&255;
    }
    if(cap)goto revoke;
    if(lk_mtk_pcie_cfg_write(io,0,0,4,2,root|0x406) || wr(io,4,2,command|0x406))goto revoke;
    if(rd(io,4,2,&command) || lk_mtk_pcie_cfg_read(io,0,0,4,2,&root) ||
       (command&0x406)!=0x406 || (root&0x406)!=0x406)goto revoke;
    return 0;
revoke:
    (void)lk_mtk_pcie_bus_master(io,0);return error;
}
