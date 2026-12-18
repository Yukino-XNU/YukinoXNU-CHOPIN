/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2014 MediaTek Inc.
 * Short PIO path adapted from MediaTek i2c-mt65xx.c (corot-t-oss).
 * The platform supplies an initialized clock/timing and exclusive ownership.
 * No DMA, interrupt routing, clock-rate guesses or shared-bus reset.
 */
#include <lk/power.h>
int lk_mtk_i2c_transfer(struct lk_mtk_i2c *b,unsigned address,
    const unsigned char *tx,unsigned nt,unsigned char *rx,unsigned nr)
{
    if(!b || !b->read16 || !b->write16 || !b->read8 || !b->write8 || !b->time_us || b->failed ||
       address<8 || address>0x77 || (!nt && !nr) || nt>16 || nr>16 ||
       (nt && !tx) || (nr && !rx))return -1;
    b->stage=1;
    if((b->read16(b->context,0x24)&1) || !b->read16(b->context,0x20))return -1;
    /* Completion/error bits are polled. Preserve and restore the AP mask. */
    lk_u16 mask=b->read16(b->context,8),control=b->read16(b->context,0x10);
    b->write16(b->context,8,0);
    b->write16(b->context,0xc,0x21f);
    b->write16(b->context,0x38,1);
    control&=~(lk_u16)(2|4|16|256|512);
    control|=0x28;
    if(nt && nr)control|=0x12;
    b->write16(b->context,0x10,control);
    b->write16(b->context,0x94,(lk_u16)((address<<1)|(!nt)));
    b->write16(b->context,0x14,(lk_u16)(nt ? nt:nr));
    b->write16(b->context,0x44,(lk_u16)(nt && nr ? nr:0));
    b->write16(b->context,0x18,(lk_u16)(nt && nr ? 2:1));
    for(unsigned i=0;i<nt;++i)b->write8(b->context,0,tx[i]);
    /* Linux disables auto-restart for an optimized single WRRD transaction;
     * its repeated START is supplied by CONTROL.DIR_CHANGE/RS instead. */
    b->stage=2;b->write16(b->context,0x24,(lk_u16)(nt && nr ? 1:0x4001));
    lk_u64 start=b->time_us(b->context);unsigned spins=0;lk_u16 status;
    do {
        status=b->read16(b->context,0xc);
        if(status&0x20f)break;
        if(++spins==200000 || b->time_us(b->context)-start>=10000){
            b->failed=1;b->stage=3;b->status=status;
            /* Quarantine an uncertain transaction; never start another one. */
            b->write16(b->context,8,mask);return -1;
        }
    }while(1);
    b->status=status;b->stage=4;
    int error=(status&0x20e)!=0;
    if(!error && nr){
        if((b->read16(b->context,0xf4)&31)<nr)error=1;
        else for(unsigned i=0;i<nr;++i)rx[i]=b->read8(b->context,0);
    }
    b->write16(b->context,0xc,status);b->write16(b->context,8,mask);
    if(error){b->stage=5;return -1;}
    b->stage=6;return 0;
}
