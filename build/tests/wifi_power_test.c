#include <lk/wifi.h>
#include <assert.h>
#include <string.h>
struct model {lk_u32 regs[1024];unsigned writes,pmic_writes,pmic_falls;int fail_mode,bad_read;lk_u64 us;};
static lk_u32 rd(void *ctx,unsigned r)
{struct model *m=ctx;assert(r<0x1000 && !(r&3));return m->bad_read ? ~0U:m->regs[r/4];}
static void wr(void *ctx,unsigned r,lk_u32 v)
{
    struct model *m=ctx;unsigned old=(m->regs[0x170/4]>>17)&1;++m->writes;
    assert(r<0x1000 && !(r&3));
    if((r==0x174 || r==0x178 || r==0x74 || r==0x78) && (v&(1U<<17)))++m->pmic_writes;
    if(r==0x4e0)++m->pmic_writes;
    if(r<0x200 && (r%16==4 || r%16==8)){
        if(r%16==4)m->regs[(r-4)/4]|=v;else m->regs[(r-8)/4]&=~v;
    }else if(!(m->fail_mode && r>=0x300))m->regs[r/4]=v;
    if(old && !(m->regs[0x170/4]&(1U<<17)))++m->pmic_falls;
}
static void delay(void *ctx,unsigned us){((struct model *)ctx)->us+=us;}
static void set(struct model *m,unsigned pin,unsigned mode,unsigned dir,unsigned value)
{
    unsigned group=pin/32*16,bit=1U<<(pin%32),shift=pin%8*4;
    m->regs[(0x300+pin/8*16)/4]|=mode<<shift;
    if(dir)m->regs[group/4]|=bit;
    if(value)m->regs[(0x100+group)/4]|=bit;
}
int main(void)
{
    const unsigned pins[]={239,241,159};struct model m={0};struct lk_gpio_io io={&m,rd,wr,delay};
    struct lk_wifi_power p={0};lk_u32 original[1024];
    set(&m,239,1,0,1);set(&m,241,0,1,1);set(&m,159,0,1,1);
    memcpy(original,m.regs,sizeof(original));
    assert(!lk_wifi_power_begin(&io,pins,&p) && p.inherited==6 && p.changed==1 && p.active);
    assert(m.us==60000 && !m.pmic_writes && !m.pmic_falls);
    assert(!lk_wifi_power_end(&p) && !p.active && !memcmp(original,m.regs,sizeof(original)));
    assert(!m.pmic_writes && !m.pmic_falls);unsigned n=m.writes;assert(!lk_wifi_power_end(&p) && n==m.writes);
    memset(&m,0,sizeof(m));set(&m,239,2,0,0);memcpy(original,m.regs,sizeof(original));
    assert(!lk_wifi_power_begin(&io,pins,&p) && !p.inherited && p.changed==7);
    assert(!lk_wifi_power_end(&p) && !memcmp(original,m.regs,sizeof(original)));
    /* High output latch on an input is not an inherited live supply. */
    memset(&m,0,sizeof(m));set(&m,241,0,0,1);
    assert(!lk_wifi_power_begin(&io,pins,&p) && !(p.inherited&2) && (p.changed&2));
    assert(!lk_wifi_power_end(&p));
    /* Alternate-function high is inherited without touching the shared pin. */
    memset(&m,0,sizeof(m));set(&m,241,2,1,1);m.regs[0x270/4]=1U<<17;
    memcpy(original,m.regs,sizeof(original));
    assert(!lk_wifi_power_begin(&io,pins,&p) && (p.inherited&2) && !(p.changed&2));
    assert(!lk_wifi_power_end(&p) && !m.pmic_writes && !m.pmic_falls && !memcmp(original,m.regs,sizeof(original)));
    /* Same alternate function actually LOW is acquired from the board's
     * declared PMIC pin, driven high without a low pulse, then restored. */
    memset(&m,0,sizeof(m));set(&m,241,2,0,1);memcpy(original,m.regs,sizeof(original));
    assert(!lk_wifi_power_begin(&io,pins,&p) && !(p.inherited&2) && (p.changed&2));
    assert(!lk_wifi_power_end(&p) && !memcmp(original,m.regs,sizeof(original)));
    memset(&m,0,sizeof(m));m.bad_read=1;assert(lk_wifi_power_begin(&io,pins,&p) && !m.writes);
    memset(&m,0,sizeof(m));m.fail_mode=1;set(&m,239,1,0,1);memcpy(original,m.regs,sizeof(original));
    assert(lk_wifi_power_begin(&io,pins,&p) && !memcmp(original,m.regs,sizeof(original)));
    const unsigned invalid[]={241,241,159};memset(&m,0,sizeof(m));assert(lk_wifi_power_begin(&io,invalid,&p) && !m.writes);
    /* Preserve unrelated and reserved mode bits in the same register. */
    m.regs[0x4d0/4]=0xfedcba98;lk_u32 value=m.regs[0x4d0/4];struct lk_gpio_state s;
    assert(!lk_mtk_gpio_snapshot(&io,239,&s) && !lk_mtk_gpio_output(&io,239,1));
    assert((m.regs[0x4d0/4]&~0x70000000U)==(value&~0x70000000U));
    assert(!lk_mtk_gpio_restore(&io,&s) && m.regs[0x4d0/4]==value);
    return 0;
}
