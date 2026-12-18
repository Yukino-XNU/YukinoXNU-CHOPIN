/* SPDX-License-Identifier: GPL-2.0
 * Copyright (C) 2019 MediaTek Inc.
 * Original authors: Stanley Chu and Peter Wang.
 * Native adaptation of MiCode corot-t-oss cb2ab59a621b:
 * drivers/scsi/ufs/ufs-mediatek.c, ufs-mediatek-sip.h,
 * drivers/phy/mediatek/phy-mtk-ufs.c and clk-mt6985-peri.c.
 * Linux runtime PM is replaced by permanently held bootstrap resources.
 * MPHY v1 uses firmware power control, never the v0 analogue register recipe.
 */
#include <platform/ufs.h>
#include <lk/ufs.h>
#include <lk/ufshci.h>
#include <lk/smccc.h>
#include <lk/memory.h>
#define FATAL_IS 0x70884U
static lk_u32 rd(const struct lk_dma_io *io,lk_u32 r){return io->read32(io->context,r);}
static void wr(const struct lk_dma_io *io,lk_u32 r,lk_u32 v){io->write32(io->context,r,v);}
static void delay(const struct lk_dma_io *io,lk_u32 us)
{lk_u64 start=io->time_us(io->context);while(io->time_us(io->context)-start<us){}}
static int wait_bits(const struct lk_dma_io *io,lk_u32 r,lk_u32 mask,lk_u32 value,lk_u32 us)
{
    lk_u64 start=io->time_us(io->context);
    for(;;){lk_u32 n=rd(io,r);if(n==0xffffffffU)return LK_BLOCK_IO;
        if((n&mask)==value)return 0;
        if(io->time_us(io->context)-start>=us)return LK_BLOCK_TIMEOUT;}
}
int mt6985_ufs_legacy_mode(const struct lk_dma_io *io,lk_u32 *mode)
{
    if(!io || !io->read32 || !mode)return LK_BLOCK_INVALID;
    *mode=rd(io,0x28);
    return *mode==0xffffffffU || (*mode&1) ? LK_BLOCK_UNSUPPORTED:0;
}
static int firmware(struct lk_ufs_link_state *s,lk_u32 command,lk_u32 a,lk_u32 b)
{
    struct lk_smc_result res;
    s->firmware_command=command;
    int error=lk_smccc_smc64(0xc2000276U,command,a,b,&res);
    s->firmware_result=error ? ~(lk_u64)0:res.a[0];
    return error || s->firmware_result ? LK_BLOCK_UNSUPPORTED:0;
}
static lk_u32 probe(const struct lk_dma_io *io,struct lk_ufs_link_state *s)
{
    const lk_u32 regs[]={0x22c0,0x22d0,0x22d4,0x22d8,0x22dc};
    const lk_u32 values[]={0x820820,0,0x55555555,0xaaaaaaaa,0xffffffff};
    lk_u32 saved[5];unsigned n=((s->ip_version>>16)&255)>=0x36 ? 5:1;
    for(unsigned i=0;i<n;++i){saved[i]=rd(io,regs[i]);wr(io,regs[i],n==1 ? 0x20:values[i]);}
    lk_u32 v=rd(io,0x22c8);
    for(unsigned i=n;i;--i)wr(io,regs[i-1],saved[i-1]);
    return v;
}
static int dme(const struct lk_dma_io *io,struct lk_ufs_link_state *s,int set,lk_u32 attr,lk_u32 value)
{return lk_ufs_uic(io,set ? 2:1,attr<<16,value,&s->uic);}
static int update(const struct lk_dma_io *io,struct lk_ufs_link_state *s,lk_u32 attr,lk_u32 clear,lk_u32 set)
{
    int error=dme(io,s,0,attr,0);
    return error ? error:dme(io,s,1,attr,(s->uic.value&~clear)|set);
}
static int reset(const struct lk_dma_io *io,const struct lk_dma_io *ao,
                 const struct lk_dma_io *pdn,struct lk_ufs_link_state *s,int device)
{
    s->stage=4;
    int error;
    /* ufs_mtk_device_reset: assert RST_n, disable HBA inside that pulse,
     * wait >=10us, release and wait >=10ms before host initialization. */
    if(device && (error=firmware(s,2,0,0)))return error;
    wr(io,REG_UTP_TRANSFER_REQ_LIST_RUN_STOP,0);
    wr(io,REG_UTP_TASK_REQ_LIST_RUN_STOP,0);
    wr(io,REG_CONTROLLER_ENABLE,0);
    error=wait_bits(io,REG_CONTROLLER_ENABLE,1,0,50000);
    if(device){
        delay(io,10);
        int released=firmware(s,2,1,0);
        if(error)return error;
        if(released)return released;
        delay(io,10000);
    }else if(error)return error;
    /* HCE=0 acknowledgement fences the old DMA before any reuse. */
    /* MT6985 reset-controller bindings: assert via SET 0x48, release via
     * CLEAR 0x4c. Linux deliberately does not assert MPHY reset (AO bit9). */
    wr(pdn,0x48,2);wr(pdn,0x48,1);wr(ao,0x48,1U<<8);
    delay(io,100);
    wr(ao,0x4c,1U<<8);wr(pdn,0x4c,1);wr(pdn,0x4c,2);
    wr(io,0x140,rd(io,0x140)|0x80);
    wr(io,0x34,1);delay(io,600);
    if((error=wait_bits(io,0x34,1,1,50000)))return error;
    /* Saved UIC error registers were collected before the reset. */
    wr(io,0x20,rd(io,0x20));
    s->restarted=1;
    return 0;
}
int mt6985_ufs_prepare(const struct lk_dma_io *io,const struct lk_dma_io *ao,
                       const struct lk_dma_io *pdn,struct lk_ufs_link_state *s,int mode)
{
    if(!s)return LK_BLOCK_INVALID;
    memset(s,0,sizeof(*s));s->stage=1;
    if(!io || !io->read32 || !io->write32 || !io->time_us ||
       !ao || !ao->read32 || !ao->write32 || !pdn || !pdn->read32 || !pdn->write32)
        return LK_BLOCK_INVALID;
    if(mode<LK_UFS_INHERITED || mode>LK_UFS_COLD)return LK_BLOCK_INVALID;
    lk_u32 queue;int error=mt6985_ufs_legacy_mode(io,&queue);if(error)return error;
    lk_ufs_snapshot(io,&s->before);
    if(s->before.enable==0xffffffffU || s->before.cap==0xffffffffU)return LK_BLOCK_IO;
    if(s->before.doorbell || s->before.task_doorbell){
        /* Only our failed slot may be aborted. Never reset a bootloader queue. */
        lk_u64 list=(lk_u64)s->before.list_high<<32|s->before.list_low;
        if(mode!=LK_UFS_RECOVER || !io->physical || list!=io->physical || s->before.task_doorbell ||
           s->before.doorbell!=1)return LK_BLOCK_BUSY;
    }
    if(mode==LK_UFS_INHERITED && !(s->before.enable&1))return LK_BLOCK_UNSUPPORTED;
    s->stage=2;
    /* Linux resume: HCI power, MPHY v1 power, bulk gate enable, refclk hold. */
    if((error=firmware(s,32,0,1)) || (error=firmware(s,32,1,1)))return error;
    wr(ao,0xc,0xf);wr(pdn,0xc,3);
    s->clock_ao=rd(ao,4);s->clock_pdn=rd(pdn,4);
    if(s->clock_ao==0xffffffffU || s->clock_pdn==0xffffffffU ||
       (s->clock_ao&15) || (s->clock_pdn&3))return LK_BLOCK_IO;
    s->stage=3;s->refclk_before=rd(io,0x144);
    if((error=firmware(s,8,1,0)))return error;
    wr(io,0x144,1);
    error=wait_bits(io,0x144,3,3,3000);
    s->refclk_after=rd(io,0x144);
    if(error){(void)firmware(s,8,0,1);return error;}
    delay(io,100);
    if((error=firmware(s,8,1,1)))return error;
    wr(io,0x24,0);wr(io,0x18,0); /* bootstrap has no runtime clock gating */
    if(mode!=LK_UFS_INHERITED && (error=reset(io,ao,pdn,s,1)))return error;
    if(rd(io,0x20)&FATAL_IS)return LK_BLOCK_IO;
    s->ip_version=rd(io,0x2240);s->probe_before=probe(io,s);
    s->stage=5;
    /* Wait for any automatic Hibern8 transition to finish, then prevent new
     * transitions. Read the debug selector for this IP generation only. */
    lk_u64 start=io->time_us(io->context);lk_u32 p=s->probe_before;
    while((p&31)>=8 && (p&31)<=13){
        if(io->time_us(io->context)-start>=20000)return LK_BLOCK_TIMEOUT;
        p=probe(io,s);
    }
    if((error=dme(io,s,1,0xd0a8,0)))return error; /* UniPro LPM off */
    lk_u32 state=p>>28;
    if(mode==LK_UFS_INHERITED && state==3){
        s->stage=6;
        if((error=lk_ufs_uic(io,0x18,0,0,&s->uic)))return error;
    }else if(mode!=LK_UFS_INHERITED || state==0 || state==1 || state==4){
        /* Full cold-probe link sequence, bounded like ufshcd_link_startup.
         * Retry failed startup by re-enabling the host, not by resetting an
         * already active link a second time. Record each attempt separately. */
        for(unsigned attempt=0;attempt<3;++attempt){
            s->stage=7;
            if((error=dme(io,s,1,0xd0a8,0)) ||
               (error=dme(io,s,1,0x155e,0)) ||
               (error=update(io,s,0xd0a6,1U<<6,0)))return error;
            error=lk_ufs_uic(io,UIC_CMD_DME_LINK_STARTUP,0,0,&s->uic);
            s->startup_result[attempt]=s->uic.result;
            s->startup_status[attempt]=rd(io,REG_CONTROLLER_STATUS);
            s->startup_probe[attempt]=s->probe_after=probe(io,s);
            s->startup_count=attempt+1;
            if(!error && (s->startup_status[attempt]&1) && (s->probe_after>>28)==2)break;
            if(!error)error=LK_BLOCK_IO;
            if(attempt==2)return error;
            if((error=reset(io,ao,pdn,s,0)))return error;
        }
        (void)rd(io,REG_UIC_ERROR_CODE_PHY_ADAPTER_LAYER);
        s->restarted=1;
    }else if(state!=2)return LK_BLOCK_UNSUPPORTED;
    s->stage=8;
    /* Match ufs_mtk_post_link: enable RX/SYS/TX clock gating, release
     * forced TX symbol clock. Do not substitute a different low-power policy. */
    if((error=update(io,s,0xd0a6,1U<<6,0xd)) ||
       (error=update(io,s,0xd0a1,1U<<5,0)))return error;
    s->probe_after=probe(io,s);
    if((s->probe_after>>28)!=2 || (rd(io,0x30)&0xf)!=0xf)return LK_BLOCK_IO;
    s->stage=9;return 0;
}

/* Native adaptation of ufs_mtk_pre_pwr_change / adjust_sync_length and
 * ufshcd_change_power_mode from the pinned corot-t-oss source above.
 * Negotiate only advertised capabilities. G1 FASTAUTO establishes HS-B
 * before the target FAST gear, including the MTK sync-length workaround. */
static int power_attr(const struct lk_dma_io *io,struct lk_ufs_power_state *s,
                       unsigned command,unsigned attr,lk_u32 *value)
{
    int error=lk_ufs_uic(io,command,attr<<16,command==2 || command==4 ? *value:0,&s->uic);
    if(!error && (command==1 || command==3))*value=s->uic.value;
    return error;
}
static int power_set(const struct lk_dma_io *io,struct lk_ufs_power_state *s,unsigned attr,lk_u32 value)
{s->changed=1;return power_attr(io,s,2,attr,&value);}
int mt6985_ufs_power(const struct lk_dma_io *io,struct lk_ufs_power_state *s,unsigned limit)
{
    if(!s || !limit || limit>5)return LK_BLOCK_INVALID;
    memset(s,0,sizeof(*s));s->stage=1;int error;
    lk_u32 rx=0,tx=0,rl=0,tl=0;
    if((error=power_attr(io,s,1,0x1571,&s->before)) ||
       (error=power_attr(io,s,1,0x1587,&rx)) || (error=power_attr(io,s,3,0x1587,&tx)) ||
       (error=power_attr(io,s,1,0x1581,&rl)) || (error=power_attr(io,s,1,0x1561,&tl)))return error;
    if(!rx || !tx)return LK_BLOCK_UNSUPPORTED;
    if(rx>5 || tx>5 || !rl || rl>2 || !tl || tl>2)return LK_BLOCK_UNSUPPORTED;
    unsigned gear=rx<tx ? rx:tx;if(gear>limit)gear=limit;
    s->rx_gear=s->tx_gear=gear;s->rx_lanes=rl;s->tx_lanes=tl;s->hs_series=2;
    s->stage=2;
    const unsigned sync_attrs[]={0x1552,0x1554,0x1556,0x15d0,0x15d6};
    for(unsigned i=0;i<gear;++i)for(unsigned peer=0;peer<2;++peer){
        lk_u32 value=0;
        if((error=power_attr(io,s,peer ? 3:1,sync_attrs[i],&value)))return error;
        if(value<0x48){value=0x48;s->changed=1;
            if((error=power_attr(io,s,peer ? 4:2,sync_attrs[i],&value)))return error;}
    }
    s->stage=3;
    if((error=power_set(io,s,0x1569,1)) || (error=power_set(io,s,0x1568,1)) ||
       (error=power_set(io,s,0x1584,1)) || (error=power_set(io,s,0x1583,1)) ||
       (error=power_set(io,s,0x1560,tl)) || (error=power_set(io,s,0x1580,rl)) ||
       (error=power_set(io,s,0x156a,2)) || (error=power_set(io,s,0x15d4,3)) ||
       (error=power_set(io,s,0x1571,0x44)))return error;
    s->stage=4;
    if((error=power_set(io,s,0x1583,gear)) || (error=power_set(io,s,0x1568,gear)) ||
       (error=power_set(io,s,0x15d4,gear>=4 ? 1:3)))return error;
    const lk_u32 timeouts[]={8191,65535,32767};
    for(unsigned i=0;i<6;++i)if((error=power_set(io,s,0x15b0+i,timeouts[i%3])))return error;
    for(unsigned i=0;i<3;++i)if((error=power_set(io,s,0xd041+i,timeouts[i])))return error;
    if((error=power_set(io,s,0x1571,0x11)))return error;
    s->stage=5;
    if((error=power_attr(io,s,1,0x1571,&s->mode)) ||
       (error=power_attr(io,s,1,0x1583,&s->rx_gear)) ||
       (error=power_attr(io,s,1,0x1568,&s->tx_gear)) ||
       (error=power_attr(io,s,1,0x1580,&s->rx_lanes)) ||
       (error=power_attr(io,s,1,0x1560,&s->tx_lanes)) ||
       (error=power_attr(io,s,1,0x156a,&s->hs_series)))return error;
    if(s->mode!=0x11 || s->rx_gear!=gear || s->tx_gear!=gear ||
       s->rx_lanes!=rl || s->tx_lanes!=tl || s->hs_series!=2)return LK_BLOCK_IO;
    s->stage=6;return 0;
}
