/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2015 MediaTek Inc.
 * Original author: Leilk Liu <leilk.liu@mediatek.com>.
 * FIFO/IPM/SW-CS sequencing adapted from MediaTek spi-mt65xx.c, Xiaomi corot
 * cb2ab59a621b17aafa4a3f349c84d9f18adf7aaf. No Linux runtime dependencies. */
#include <lk/spi.h>
#define CMD 0x18
#define CS (1U<<7)
#define BASE ((1U<<12)|(1U<<13)|(1U<<18)|(1U<<19))
static void reset(struct lk_spi *b)
{
    b->write(b->context,CMD,BASE|4);
    b->write(b->context,CMD,BASE);
}
int lk_mtk_spi_init(struct lk_spi *b)
{
    if(!b || !b->read || !b->write || !b->time_us || !b->speed_hz ||
       b->source_hz>1000000000 || b->speed_hz<100000 ||
       b->speed_hz>b->source_hz/2 || !b->timeout_us || b->timeout_us>1000000 || b->pad>3)return -1;
    lk_u32 div=(b->source_hz+b->speed_hz-1)/b->speed_hz;
    lk_u32 half=(div+1)/2;
    if(!half || half>65536)return -1;
    reset(b);b->failed=0;
    b->write(b->context,0,1|(1U<<16));
    b->write(b->context,0x28,(half-1)|((half-1)<<16));
    b->write(b->context,0x40,0); /* single wire, full duplex */
    b->write(b->context,0x24,b->pad);
    (void)b->read(b->context,0x1c); /* clear acknowledged old status */
    return 0;
}
int lk_mtk_spi_transfer(struct lk_spi *b,const unsigned char *tx,unsigned char *rx,lk_u32 size)
{
    if(!b || !tx || !rx || !size || size>1056 || b->failed)return -1;
    lk_u32 half=((b->source_hz+b->speed_hz-1)/b->speed_hz+1)/2;
    b->write(b->context,0,1|(1U<<16));
    b->write(b->context,0x28,(half-1)|((half-1)<<16));
    b->write(b->context,0x40,0);b->write(b->context,0x24,b->pad);
    b->write(b->context,CMD,BASE|CS);
    for(lk_u32 at=0;at<size;){
        lk_u32 n=size-at;if(n>32)n=32;
        b->write(b->context,4,((n-1)<<16));
        for(lk_u32 i=0;i<n;i+=4){
            lk_u32 word=0;
            for(lk_u32 j=0;j<4 && i+j<n;++j)word|=(lk_u32)tx[at+i+j]<<(8*j);
            b->write(b->context,0x10,word);
        }
        b->write(b->context,CMD,BASE|CS|1);
        lk_u64 start=b->time_us(b->context);unsigned polls=0;
        while(!(b->read(b->context,0x20)&1)){
            if(++polls>=100000 || b->time_us(b->context)-start>=b->timeout_us){
                reset(b);b->failed=1;return -3;
            }
        }
        (void)b->read(b->context,0x1c);
        for(lk_u32 i=0;i<n;i+=4){
            lk_u32 word=b->read(b->context,0x14);
            for(lk_u32 j=0;j<4 && i+j<n;++j)rx[at+i+j]=(unsigned char)(word>>(8*j));
        }
        at+=n;
    }
    reset(b);return 0;
}
