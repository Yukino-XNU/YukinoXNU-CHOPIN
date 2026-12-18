#include <lk/pcie.h>
#include <platform/pcie.h>
#include <assert.h>
#include <string.h>
struct model {
    lk_u32 regs[7][4096],root[1024],endpoint[1024],selector;
    unsigned cfg_writes,mac_accesses;lk_u64 now;
    int no_ack,protect_stuck,clock_stuck,no_link,bad_bar;
};
struct bank {struct model *m;unsigned id;};
static lk_u32 read32(void *ctx,unsigned off)
{
    struct bank *b=ctx;struct model *m=b->m;assert(off<0x4000 && !(off&3));
    if(b->id==6){++m->mac_accesses;
        if(off>=0x1000 && off<0x2000){
            unsigned n=(off-0x1000)/4;lk_u32 *cfg=(m->selector&0xff00) ? m->endpoint:m->root;
            if(cfg==m->endpoint){
                if(n==4 && cfg[n]==0xffffffffU)return 0xffe00004U;
                if(n==5 && cfg[n]==0xffffffffU)return 0xffffffffU;
                if(n==4 && m->bad_bar && cfg[n]==0x30000004)return 4;
            }
            return cfg[n];
        }
    }
    return m->regs[b->id][off/4];
}
static void write32(void *ctx,unsigned off,lk_u32 value)
{
    struct bank *b=ctx;struct model *m=b->m;assert(off<0x4000 && !(off&3));
    if(b->id==6){++m->mac_accesses;
        if(off==0x140)m->selector=value;
        if(off>=0x1000 && off<0x2000){
            ++m->cfg_writes;lk_u32 *cfg=(m->selector&0xff00) ? m->endpoint:m->root;
            unsigned mask=(m->selector>>16)&15;lk_u32 v=cfg[(off-0x1000)/4];
            for(unsigned i=0;i<4;++i)if(mask&(1U<<i))v=(v&~(255U<<(8*i)))|(value&(255U<<(8*i)));
            cfg[(off-0x1000)/4]=v;return;
        }
        if(off==0x148 && !(value&15) && !m->no_link)m->regs[6][0x154/4]=0x100;
    }
    if(b->id==0 && (off==0xe18 || off==0xe20)){
        value&=~((1U<<30)|(1U<<31)|(1U<<12));
        if(!m->no_ack){if(value&4)value|=1U<<30;if(value&8)value|=1U<<31;}
        if(value&(1U<<8))value|=1U<<12;
    }
    if(b->id==1 && off==0x238 && !m->protect_stuck)m->regs[1][0x240/4]&=~value;
    if(b->id==2 && off==0x1c && !m->clock_stuck)m->regs[2][0x14/4]&=~value;
    m->regs[b->id][off/4]=value;
}
static lk_u64 now(void *ctx){return ((struct bank *)ctx)->m->now++;}
static void delay(void *ctx,unsigned us){((struct bank *)ctx)->m->now+=us;}
static void init(struct model *m,struct bank b[7],struct mt6985_pcie_banks *all)
{
    memset(m,0,sizeof(*m));m->regs[0][0xe18/4]=0x132;m->regs[0][0xe20/4]=0x12;
    m->regs[1][0x240/4]=(1U<<11)|(1U<<13);m->regs[2][0x14/4]=0x3f;
    m->endpoint[0]=0x663914c3;m->endpoint[2]=0x02800001;m->endpoint[4]=4;
    struct lk_pcie_io *ios[]={&all->spm,&all->vlp,&all->clocks,&all->rc,&all->sif,&all->ckm,&all->mac};
    for(unsigned i=0;i<7;++i){b[i]=(struct bank){m,i};*ios[i]=(struct lk_pcie_io){&b[i],read32,write32,now,delay};}
}
int main(void)
{
    static struct model m;struct bank banks[7];struct mt6985_pcie_banks b;struct mt6985_pcie_state s;
    init(&m,banks,&b);assert(!mt6985_pcie_start(&b,&s) && s.stage==7 && (s.link&0x100));
    assert(m.regs[2][0xc/4]==3 && !m.regs[6][0x180/4] && m.root[6]==0x00010100);
    m.endpoint[1]=0xabcd0000;
    assert(!lk_mtk_pcie_cfg_write(&b.mac,1,0,4,2,2) && m.endpoint[1]==0xabcd0002);
    lk_u32 v=0;
    assert(!lk_mtk_pcie_cfg_read(&b.mac,1,0,6,2,&v) && v==0xabcd);
    unsigned writes=m.cfg_writes;
    assert(lk_mtk_pcie_cfg_write(&b.mac,1,0,5,2,1) && m.cfg_writes==writes);
    struct lk_pcie_endpoint ep;
    assert(!lk_mtk_pcie_endpoint(&b.mac,0x30000000,0x03c00000,&ep));
    assert(ep.vendor==0x14c3 && ep.device==0x6639 && ep.bar_size==0x200000 && ep.stage==4);
    assert(m.endpoint[4]==0x30000004 && m.endpoint[5]==0 && (m.endpoint[1]&0xffff)==2);
    assert(m.root[8]==0x30103000 && !(m.root[1]&4));
    m.endpoint[0x34/4]=0x40;m.endpoint[0x40/4]=0x00815005;m.endpoint[0x50/4]=0x80000011;
    assert(!lk_mtk_pcie_bus_master(&b.mac,1) && (m.endpoint[1]&0x406)==0x406 && (m.root[1]&0x406)==0x406);
    assert(m.endpoint[0x40/4]==0x00805005 && m.endpoint[0x50/4]==0x40000011);
    assert((m.endpoint[1]>>16)==0xabcd);
    assert(!lk_mtk_pcie_bus_master(&b.mac,0) && !(m.endpoint[1]&4) && !(m.root[1]&4));
    m.endpoint[0x40/4]=0x00014005; /* cyclic capability must not enable DMA */
    assert(lk_mtk_pcie_bus_master(&b.mac,1) && !(m.endpoint[1]&4) && !(m.root[1]&4));
    m.endpoint[1]|=4;writes=m.cfg_writes;
    assert(lk_mtk_pcie_endpoint(&b.mac,0x30000000,0x03c00000,&ep) && m.cfg_writes==writes);
    init(&m,banks,&b);m.regs[6][0x154/4]=0x100;m.bad_bar=1;
    m.root[8]=0xabc00000;m.regs[6][0x800/4]=0x12345001;
    assert(lk_mtk_pcie_endpoint(&b.mac,0x30000000,0x03c00000,&ep));
    assert(m.endpoint[4]==4 && m.endpoint[5]==0 && m.endpoint[1]==0 &&
        m.root[8]==0xabc00000 && m.regs[6][0x800/4]==0x12345001);
    init(&m,banks,&b);v=0x1234;assert(lk_mtk_pcie_cfg_read(&b.mac,1,0,0,4,&v) && v==0x1234);
    init(&m,banks,&b);m.no_ack=1;assert(mt6985_pcie_start(&b,&s) && s.stage==2 && !m.mac_accesses);
    init(&m,banks,&b);m.protect_stuck=1;assert(mt6985_pcie_start(&b,&s) && s.stage==4 && !m.mac_accesses);
    init(&m,banks,&b);m.clock_stuck=1;assert(mt6985_pcie_start(&b,&s) && s.stage==4 && !m.mac_accesses);
    init(&m,banks,&b);m.no_link=1;assert(mt6985_pcie_start(&b,&s) && s.stage==6 && !m.cfg_writes);
    return 0;
}
