#include <lk/power.h>
#include <assert.h>
#include <string.h>
struct model {unsigned gauge[256];unsigned char charger[256],tcpc[256];unsigned writes,kicks;int fail,clamp;};
static int xfer(void *ctx,unsigned address,const unsigned char *tx,unsigned nt,unsigned char *rx,unsigned nr)
{
    struct model *m=ctx;assert(tx && nt && nt<=2);if(m->fail)return -1;
    if(address==0x55){assert(nt==1 && nr==2);unsigned v=m->gauge[tx[0]];rx[0]=(unsigned char)v;rx[1]=(unsigned char)(v>>8);return 0;}
    if(address==0x4e){assert(nt==1 && nr && nr<=4);memcpy(rx,m->tcpc+tx[0],nr);return 0;}
    assert(address==0x34);if(nt==1){assert(nr==1);rx[0]=m->charger[tx[0]];return 0;}
    assert(!nr);unsigned r=tx[0];
    assert(r==0x20 || r==0x22 || r==0x23 || r==0x25 || r==0x26 || r==0x27 || r==0x28 || r==0x2a || r==0x50);
    ++m->writes;m->charger[r]=tx[1];
    if(m->clamp && r==0x22)m->charger[r]|=128;
    if(r==0x2a && (tx[1]&4)){++m->kicks;m->charger[r]&=~4U;}return 0;
}
static struct model normal(void)
{
    struct model m={0};m.gauge[0x2c]=63;m.gauge[6]=2980;m.gauge[8]=4020;
    m.gauge[0xc]=350;m.gauge[0x14]=300;m.gauge[0x10]=3100;m.gauge[0x12]=4900;
    m.gauge[0x3c]=5000;m.gauge[0x2a]=182;m.charger[0]=0x72;
    m.charger[0xe0]=1;m.charger[0x34]=4;m.charger[0x51]=15;m.charger[0x22]=128;return m;
}
static void protocols(void)
{
    struct model m=normal();struct lk_power_bus b={&m,xfer};struct lk_battery_sample s;
    assert(!lk_bq28z610_sample(&b,0x55,&s));assert(s.soc==63 && s.voltage_mv==4020);
    assert(s.temperature_decic==250 && s.current_ma==350 && s.full_mah==4900 && !m.writes);
    m.gauge[0xc]=65536-700;m.gauge[0x14]=65536-600;
    assert(!lk_bq28z610_sample(&b,0x55,&s));assert(s.current_ma==-700 && s.average_ma==-600);
    struct lk_battery_sample before=s;m.gauge[0x2c]=101;
    assert(lk_bq28z610_sample(&b,0x55,&s));assert(!memcmp(&s,&before,sizeof(s)));
    m=normal();assert(!lk_mt6375_identify(&b,0x34));m.charger[0]=0xff;
    assert(lk_mt6375_identify(&b,0x34));m=normal();
    assert(!lk_bq28z610_sample(&b,0x55,&s));assert(!lk_mt6375_poll(&b,0x34,&s,1));
    assert(s.external && s.charging && s.input_limit_ma==500);
    assert((m.charger[0x25]&127)==30 && (m.charger[0x26]&63)==10);
    assert((m.charger[0x20]&11)==3 && m.charger[0x22]==18 && m.charger[0x23]==5);
    assert(m.charger[0x2a]==8 && m.kicks==1 && (m.charger[0x27]&128));
    unsigned writes=m.writes;assert(!lk_mt6375_poll(&b,0x34,&s,1));assert(m.writes==writes+1 && m.kicks==2);
    m.charger[0x51]=13;assert(!lk_mt6375_poll(&b,0x34,&s,1));assert(s.input_limit_ma==100 && m.charger[0x22]==2);
    s.temperature_decic=451;assert(!lk_mt6375_poll(&b,0x34,&s,1));assert(!s.charging && !(m.charger[0x20]&1));
    s.temperature_decic=250;assert(!lk_mt6375_poll(&b,0x34,&s,0));assert(!(m.charger[0x20]&1));
    m.charger[0x34]=15;assert(!lk_mt6375_poll(&b,0x34,&s,1));assert(!(m.charger[0x20]&1));
    m.fail=1;assert(lk_mt6375_poll(&b,0x34,&s,1));
}
static void source_and_inhibits(void)
{
    struct model m=normal();struct lk_power_bus b={&m,xfer};struct lk_battery_sample s;
    /* Recorded TCPCI ID, fixed Rd, partner 1.5 A on CC1. No register writes. */
    memcpy(m.tcpc,"\xcf\x29\x75\x63",4);m.tcpc[0x1a]=0xa;m.tcpc[0x1d]=2;m.tcpc[0x1e]=4;
    assert(lk_mt6375_typec_current(&b,0x4e)==1500 && !m.writes);
    m.tcpc[0x1d]=12;assert(lk_mt6375_typec_current(&b,0x4e)==3000);
    m.tcpc[0x1d]=1;assert(lk_mt6375_typec_current(&b,0x4e)==500);
    m.tcpc[0x1a]=5;assert(!lk_mt6375_typec_current(&b,0x4e)); /* source Rp */
    m.tcpc[0x1a]=0x4a;m.tcpc[0x1d]=0x12;assert(lk_mt6375_typec_current(&b,0x4e)==1500);
    m.tcpc[0x1d]=2;assert(!lk_mt6375_typec_current(&b,0x4e)); /* DRP source result */
    m.tcpc[0x1d]=0x32;assert(!lk_mt6375_typec_current(&b,0x4e)); /* toggling */
    m.tcpc[0x1d]=0x1a;assert(!lk_mt6375_typec_current(&b,0x4e)); /* both CCs */
    m.tcpc[0x1d]=0x12;m.tcpc[0x1e]=0x14;assert(!lk_mt6375_typec_current(&b,0x4e));
    m.tcpc[0x1e]=0x44;assert(!lk_mt6375_typec_current(&b,0x4e));
    m.tcpc[0x1e]=0;assert(!lk_mt6375_typec_current(&b,0x4e));
    m.tcpc[0]=0xff;assert(!lk_mt6375_typec_current(&b,0x4e) && !m.writes);
    /* BC1.2 enabling preserves detection time and every unrelated bit. */
    m.charger[0x50]=0x31;assert(!lk_mt6375_bc12(&b,0x34,1) && m.charger[0x50]==0xb1);
    assert(!lk_mt6375_bc12(&b,0x34,0) && m.charger[0x50]==0x31);
    assert(!lk_bq28z610_sample(&b,0x55,&s));m.charger[0x51]=0;s.typec_current_ma=1500;
    s.current_ma=-200; /* active charger can coexist with net discharge */
    m.charger[0x23]=41; /* inherited 8 V MIVR must not prevent ordinary input */
    assert(!lk_mt6375_poll(&b,0x34,&s,1) && s.charging && s.current_ma==-200 &&
        s.input_limit_ma==500 && m.charger[0x23]==5 && !s.charge_inhibit);
    s.typec_current_ma=500;assert(!lk_mt6375_poll(&b,0x34,&s,1) && s.input_limit_ma==100);
    s.typec_current_ma=0;assert(!lk_mt6375_poll(&b,0x34,&s,1) && s.input_limit_ma==100);
    s.temperature_decic=-1;assert(!lk_mt6375_poll(&b,0x34,&s,1) && s.charge_inhibit==LK_CHARGE_TEMPERATURE && !s.charger_enabled);
    s.temperature_decic=250;assert(!lk_mt6375_poll(&b,0x34,&s,0) && s.charge_inhibit==LK_CHARGE_PUMPS);
    m.charger[0x20]=64;assert(!lk_mt6375_poll(&b,0x34,&s,1) && s.charge_inhibit==LK_CHARGE_BATFET);
    m.charger[0x20]=4;
    assert(!lk_mt6375_poll(&b,0x34,&s,1) && s.charge_inhibit==LK_CHARGE_OTG && m.charger[0x20]==4);
    m.charger[0x20]=0;m.charger[0x34]=15;
    assert(!lk_mt6375_poll(&b,0x34,&s,1) && s.charge_inhibit==LK_CHARGE_OTG);
    m.charger[0x34]=8;assert(!lk_mt6375_poll(&b,0x34,&s,1) && s.charge_inhibit==LK_CHARGE_FAULT);
    m.charger[0x34]=4;m.charger[0xe0]=0;
    assert(!lk_mt6375_poll(&b,0x34,&s,1) && s.charge_inhibit==LK_CHARGE_NO_INPUT);
    m=normal();assert(!lk_bq28z610_sample(&b,0x55,&s));m.clamp=1;
    assert(lk_mt6375_poll(&b,0x34,&s,1) && !(m.charger[0x20]&1));
}
static void board_current_limits(void)
{
    struct model m=normal();struct lk_power_bus b={&m,xfer};struct lk_battery_sample s;
    const struct lk_charge_limits limits={1500,1500,500,100,400};
    assert(!lk_bq28z610_sample(&b,0x55,&s));s.typec_current_ma=3000;
    assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits));
    assert(s.input_limit_ma==1500 && s.charge_limit_ma==1500 && m.charger[0x22]==58 && m.charger[0x26]==30);
    unsigned writes=m.writes;
    assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits) && m.writes==writes+1);
    s.temperature_decic=400;assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits));
    assert(s.charge_limit_ma==500 && m.charger[0x26]==10);
    s.temperature_decic=100;assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits) && s.charge_limit_ma==500);
    s.temperature_decic=315;s.voltage_mv=3499;
    assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits) && s.charge_limit_ma==500);
    s.voltage_mv=3612;m.charger[0x51]=0;s.typec_current_ma=1500;
    assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits) && s.charge_limit_ma==1500 && s.input_limit_ma==1500);
    s.typec_current_ma=500;
    assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits) && s.input_limit_ma==100 && s.charge_limit_ma==500);
    s.typec_current_ma=2000; /* unsupported values cannot manufacture an Rp offer */
    assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits) && s.input_limit_ma==100);
    m.charger[0x51]=14;s.typec_current_ma=0;
    assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits) && s.input_limit_ma==1500);
    s.temperature_decic=451;
    assert(!lk_mt6375_poll_limits(&b,0x34,&s,1,&limits) && !s.charger_enabled && !s.charging);
    struct lk_charge_limits bad=limits;bad.input_ma=4000;writes=m.writes;
    assert(lk_mt6375_poll_limits(&b,0x34,&s,1,&bad) && m.writes==writes);
}
struct controller {lk_u16 reg[1024];unsigned char fifo[16];unsigned count,read,started,bytes_written;lk_u64 time;int nack,hang;};
static lk_u16 rd(void *ctx,unsigned off)
{
    struct controller *c=ctx;assert(off!=0);if(off==0xc && c->started)return c->hang ? 0:c->nack ? 2:1;
    if(off==0xf4)return (lk_u16)(c->count-c->read);
    return c->reg[off/2];
}
static void wr(void *ctx,unsigned off,lk_u16 value)
{
    struct controller *c=ctx;assert(off!=0);if(off==0xc){c->started=0;return;}c->reg[off/2]=value;
    if(off==0x24){c->started=1;c->count=2;c->read=0;c->fifo[0]=0x34;c->fifo[1]=0x12;}
}
static lk_u64 ticks(void *ctx){return ++((struct controller *)ctx)->time;}
static unsigned char rd8(void *ctx,unsigned off)
{struct controller *c=ctx;assert(off==0 && c->read<c->count);return c->fifo[c->read++];}
static void wr8(void *ctx,unsigned off,unsigned char value)
{struct controller *c=ctx;assert(off==0);(void)value;++c->bytes_written;}
static void controller(void)
{
    struct controller c={0};c.reg[0x20/2]=123;c.reg[8/2]=0x55;
    struct lk_mtk_i2c b={.context=&c,.read16=rd,.write16=wr,.read8=rd8,.write8=wr8,.time_us=ticks};unsigned char command=0x2c,data[2];
    assert(!lk_mtk_i2c_transfer(&b,0x55,&command,1,data,2));
    assert(data[0]==0x34 && data[1]==0x12 && c.reg[8/2]==0x55);
    assert(c.reg[0x94/2]==0xaa && c.reg[0x18/2]==2 && c.reg[0x44/2]==2 && c.reg[0x24/2]==1);
    c.reg[0x24/2]=0;unsigned char write[2]={0x20,3};
    assert(!lk_mtk_i2c_transfer(&b,0x34,write,2,0,0));
    assert(c.reg[0x94/2]==0x68 && c.reg[0x18/2]==1 && c.reg[0x44/2]==0 &&
           c.bytes_written==3 && c.reg[0x24/2]==0x4001);
    c.reg[0x24/2]=0;c.nack=1;assert(lk_mtk_i2c_transfer(&b,0x55,&command,1,data,2));
    c.reg[0x24/2]=0;c.nack=0;c.hang=1;assert(lk_mtk_i2c_transfer(&b,0x55,&command,1,data,2));
    assert(b.failed && b.stage==3);unsigned started=c.started;
    assert(lk_mtk_i2c_transfer(&b,0x55,&command,1,data,2));assert(c.started==started);
}
int main(void){protocols();source_and_inhibits();board_current_limits();controller();return 0;}
