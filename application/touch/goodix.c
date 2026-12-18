/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (C) 2020-2021 Goodix, Inc.
 * Berlin wire format from Goodix goodix_brl_hw.c/goodix_brl_spi.c in Xiaomi
 * cb2ab59a621b17aafa4a3f349c84d9f18adf7aaf. Firmware stays in the controller;
 * this driver never erases/programs firmware or accepts unchecked IC offsets. */
#include <lk/goodix.h>
static lk_u16 le16(const unsigned char *p){return (lk_u16)(p[0]|((lk_u16)p[1]<<8));}
static lk_u32 le32(const unsigned char *p){return le16(p)|((lk_u32)le16(p+2)<<16);}
static int checksum(const unsigned char *p,lk_u32 n)
{
    if(n<2)return -1;
    lk_u32 sum=0;for(lk_u32 i=0;i<n-2;++i)sum+=p[i];
    return (sum&65535)==le16(p+n-2) ? 0:-1;
}
static int access(struct lk_goodix *g,lk_u32 addr,unsigned char *data,lk_u32 n,int write)
{
    unsigned char tx[1056]={0},rx[1056];
    unsigned head=write ? 5:g->prefix;
    if(!g->transfer || !n || n>1024 || (head!=5 && head!=8 && head!=9) || addr>0xffffff-n)return -1;
    tx[0]=write ? 0xf0:0xf1;
    for(unsigned i=0;i<4;++i)tx[1+i]=(unsigned char)(addr>>(24-8*i));
    for(unsigned i=5;i<head;++i)tx[i]=0xff;
    if(write)for(lk_u32 i=0;i<n;++i)tx[head+i]=data[i];
    int error=g->transfer(g->context,tx,rx,n+head);if(error)return error;
    if(!write)for(lk_u32 i=0;i<n;++i)data[i]=rx[head+i];
    return 0;
}
int lk_goodix_info(struct lk_goodix *g,const unsigned char *p,lk_u32 size)
{
    if(!g || !p || size<100 || size>1024 || le16(p)!=size || checksum(p,size))return -1;
    /* version(16), feature(10), four scalar parameters, then five bounded
     * variable frequency tables. All lengths are firmware supplied. */
    lk_u32 at=2+16+10+4;
    /* Stock corot goodix_core.ko BTF/disassembly: active rates <=5,
     * mutual/self TX/self RX <=10 each, stylus rates <=8. */
    static const unsigned char limits[5]={5,10,10,10,8};
    for(unsigned i=0;i<5;++i){
        if(at>=size-2)return -1;
        unsigned n=p[at++];if(n>limits[i] || n*2>size-2-at)return -1;
        at+=n*2;
    }
    if(at>size-2 || size-2-at<114)return -1;
    lk_u32 command=le32(p+at),event=le32(p+at+44),esd=le32(p+at+110);
    if(command<0x10000 || command>0xfffff || event<0x10000 || event>0xfffff ||
       le16(p+at+48)!=8 || le16(p+at+50)!=8 || (esd && (esd<0x10000 || esd>0xfffff)))return -1;
    g->command_addr=command;g->event_addr=event;g->esd_addr=esd;g->config_id=le32(p+6);return 0;
}
int lk_goodix_open(struct lk_goodix *g)
{
    if(!g || !g->max_x || !g->max_y)return -1;
    unsigned char version[28],info[1024];g->event_addr=0;
    for(unsigned mode=0;mode<2;++mode){
        g->prefix=mode ? 9:8;
        if(access(g,mode ? 0x1000c:0x10014,version,sizeof(version),0) || checksum(version,sizeof(version)))continue;
        unsigned printable=0;
        for(unsigned i=0;i<8;++i){unsigned ch=version[10+i];if(ch>=0x20 && ch<=0x7e)++printable;g->product[i]=ch>=0x20 && ch<=0x7e ? (char)ch:0;}
        g->product[8]=0;if(printable<4)continue;
        lk_u32 address=mode ? 0x10068:0x10070;
        if(access(g,address,info,2,0))continue;
        unsigned n=le16(info);if(n<100 || n>1024)continue;
        if(!access(g,address,info,n,0) && !lk_goodix_info(g,info,n))return 0;
    }
    return -2;
}
int lk_goodix_frame(struct lk_goodix *g,const unsigned char *p,lk_u32 size,struct lk_touch_frame *out)
{
    if(!g || !p || !out || size<8 || checksum(p,8) || !(p[0]&0x80))return -1;
    unsigned count=p[2]&15;
    if(count>10 || size<8+count*8+2)return -1;
    struct lk_touch_frame frame={0};
    /* Stock distinguishes pen/hover (types 1/3), not "nonzero = invalid".
     * Other low-nibble finger flags are consumed by goodix_parse_finger.
     * Pen has a two-point checksum; release fingers without inventing a pen. */
    if(count && (p[8]&13)==1){
        if(size<26 || checksum(p+8,18))return -1;
        *out=frame;return 1;
    }
    if(count && checksum(p+8,count*8+2))return -1;
    for(unsigned i=0;i<count;++i){
        const unsigned char *point=p+8+i*8;unsigned id=point[0]>>4;
        if(id>=10 || (frame.mask&(1U<<id)))return -1;
        unsigned x=le16(point+2),y=le16(point+4);
        if(x>g->max_x || y>g->max_y)return -1;
        frame.mask|=1U<<id;frame.x[id]=(lk_u16)x;frame.y[id]=(lk_u16)y;
    }
    *out=frame;return 1;
}
int lk_goodix_poll(struct lk_goodix *g,struct lk_touch_frame *out)
{
    if(!g || !out || !g->event_addr)return -1;
    g->header[0]=0;g->request=0;
    unsigned char data[90]={0};int error=access(g,g->event_addr,data,26,0);
    if(error)return error;
    for(unsigned i=0;i<8;++i){g->header[i]=data[i];g->point[i]=data[i+8];}
    g->request=0;
    if(!data[0])return 0;
    if(checksum(data,8))return -1;
    unsigned count=data[2]&15;
    if((data[0]&0x80) && count<=10 && count>2){
        error=access(g,g->event_addr+26,data+26,(count-2)*8,0);if(error)return error;
    }
    unsigned char zero=0;
    if(access(g,g->event_addr,&zero,1,1))return -2;
    if(!(data[0]&0x80)){
        if(data[0]&0x40){g->request=data[2];return -4;}
        return 0;
    }
    return lk_goodix_frame(g,data,sizeof(data),out);
}
int lk_goodix_feed_esd(struct lk_goodix *g)
{
    if(!g || !g->event_addr)return -1;
    if(!g->esd_addr)return 0;
    unsigned char value=0xaa;
    return access(g,g->esd_addr,&value,1,1);
}
