/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2021 MediaTek Inc.
 * corot-t-oss: pcie-mediatek-gen3.c, mtk-scpsys{-mt6985,}.c,
 * clk-mt6985-peri.c and mtk-srclken-rc-hw-v1.c. PCIe0 bootstrap only.
 */
#include <platform/pcie.h>
static lk_u32 rd(const struct lk_pcie_io *io,unsigned r){return io->read32(io->context,r);}
static void wr(const struct lk_pcie_io *io,unsigned r,lk_u32 v){io->write32(io->context,r,v);}
static int modify(const struct lk_pcie_io *io,unsigned r,lk_u32 clear,lk_u32 set)
{
    lk_u32 v=rd(io,r);if(v==0xffffffffU)return -2;
    wr(io,r,(v&~clear)|set);return 0;
}
static int wait(const struct lk_pcie_io *io,unsigned r,lk_u32 mask,lk_u32 desired,unsigned timeout)
{
    lk_u64 start=io->time_us(io->context);
    for(unsigned n=0;n<100000;++n){lk_u32 v=rd(io,r);
        if(v==0xffffffffU)return -2;
        if((v&mask)==desired)return 0;
        if(io->time_us(io->context)-start>=timeout)return -3;
        io->delay_us(io->context,10);
    }
    return -3;
}
static int domain(const struct lk_pcie_io *io,unsigned r)
{
    int error;
    if((error=modify(io,r,0,4)) || (error=wait(io,r,1U<<30,1U<<30,100000)))return error;
    io->delay_us(io->context,50);
    if((error=modify(io,r,0,8)) || (error=wait(io,r,1U<<31,1U<<31,100000)))return error;
    if((error=modify(io,r,16,0)) || (error=modify(io,r,2,0)))return error;
    return modify(io,r,0,1);
}
int mt6985_pcie_start(const struct mt6985_pcie_banks *b,struct mt6985_pcie_state *s)
{
    if(!b || !s)return -1;
    const struct lk_pcie_io *all[]={&b->spm,&b->vlp,&b->clocks,&b->rc,&b->sif,&b->ckm,&b->mac};
    for(unsigned i=0;i<sizeof(all)/sizeof(all[0]);++i)
        if(!all[i]->read32 || !all[i]->write32 || !all[i]->time_us || !all[i]->delay_us)return -1;
    *s=(struct mt6985_pcie_state){.stage=1};int e;
    /* Subsystem7 is PCIe, SW_FPM only; keep every other shared clock vote. */
    if((e=modify(&b->rc,0x74,1U<<7,0)) || (e=modify(&b->rc,0x3c,0x38,0x18)))return e;
    wr(&b->clocks,0xc,3); /* clear PCIe0 reset only, never PCIe1 */
    wr(&b->clocks,0x1c,1U<<5);
    s->stage=2;
    if((e=domain(&b->spm,0xe20)))return e;
    wr(&b->vlp,0x238,1U<<13);
    s->phy=rd(&b->spm,0xe20);s->stage=3;
    if((e=domain(&b->spm,0xe18)))return e;
    wr(&b->clocks,0x1c,1); /* MAC SRAM needs its subsystem26M clock */
    if((e=modify(&b->spm,0xe18,1U<<8,0)) || (e=wait(&b->spm,0xe18,1U<<12,0,100000)) ||
       (e=modify(&b->spm,0xe18,0,1U<<6)))return e;
    b->spm.delay_us(b->spm.context,1);
    if((e=modify(&b->spm,0xe18,1U<<5,0)))return e;
    wr(&b->vlp,0x238,1U<<11);wr(&b->clocks,0x1c,0x3f);
    s->mac=rd(&b->spm,0xe18);s->protect=rd(&b->vlp,0x240);s->stage=4;
    /* Refuse MAC access while isolation/clock gates remain asserted. */
    if(s->protect==0xffffffffU || (s->protect&((1U<<11)|(1U<<13))) || (rd(&b->clocks,0x14)&0x3f))return -2;
    if((e=modify(&b->sif,0x28,0,0x3000)) || (e=modify(&b->sif,0x50,1U<<13,0)) ||
       (e=modify(&b->ckm,0x3c,0,0x3000)))return e;
    s->stage=5;
    if((e=modify(&b->mac,0x80,0,1)) || (e=modify(&b->mac,0x9c,0xffffff00U,0x06040000U)))return e;
    wr(&b->mac,0x180,0); /* no interrupt enabled without a real handler */
    if((e=modify(&b->mac,0x348,2,1U<<12)) || (e=modify(&b->mac,0x148,0,15)))return e;
    b->mac.delay_us(b->mac.context,100000);
    if((e=modify(&b->mac,0x148,15,0)))return e;
    s->stage=6;e=wait(&b->mac,0x154,0x100,0x100,1000000);
    s->link=rd(&b->mac,0x154);s->ltssm=rd(&b->mac,0x150);
    if(e)return e;
    /* Root bus0 -> endpoint bus1; restrict subordinate bus to our one link. */
    if(lk_mtk_pcie_cfg_write(&b->mac,0,0,0x18,4,0x00010100))return -2;
    lk_u32 ctl;
    if(lk_mtk_pcie_cfg_read(&b->mac,0,0,0xa8,4,&ctl) ||
       lk_mtk_pcie_cfg_write(&b->mac,0,0,0xa8,4,(ctl&~15U)|2))return -2;
    s->stage=7;return 0;
}
