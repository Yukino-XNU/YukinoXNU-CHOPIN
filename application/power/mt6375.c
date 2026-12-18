/* MT6375 PMU bank is SMBus address 0x34, with 8-bit register commands.
 * Register/field encodings: Xiaomi corot-t-oss mt6375-charger.c and mfd/mt6375.c.
 */
#include <lk/power.h>
static int get(const struct lk_power_bus *b,unsigned a,unsigned reg,unsigned *v)
{unsigned char c=(unsigned char)reg,r;if(b->transfer(b->context,a,&c,1,&r,1))return -1;*v=r;return 0;}
static int update(const struct lk_power_bus *b,unsigned a,unsigned reg,unsigned mask,unsigned value)
{
    unsigned old,verify;if(get(b,a,reg,&old))return -1;
    unsigned char data[2]={(unsigned char)reg,(unsigned char)((old&~mask)|(value&mask))};
    if(data[1]!=old && b->transfer(b->context,a,data,2,0,0))return -1;
    if(get(b,a,reg,&verify) || ((verify^data[1])&mask))return -1;
    return 0;
}
int lk_mt6375_identify(const struct lk_power_bus *b,unsigned a)
{unsigned id;return !b || !b->transfer || get(b,a,0,&id) || (id&0xf0)!=0x70 ? -1:0;}
int lk_mt6375_stop(const struct lk_power_bus *b,unsigned a)
{return !b || !b->transfer ? -1:update(b,a,0x20,1,0);}
int lk_mt6375_bc12(const struct lk_power_bus *b,unsigned a,int enable)
{return !b || !b->transfer ? -1:update(b,a,0x50,0x80,enable ? 0x80:0);}
unsigned lk_mt6375_typec_current(const struct lk_power_bus *b,unsigned a)
{
    unsigned char reg=0,id[4];unsigned role,cc,power;
    if(!b || !b->transfer || b->transfer(b->context,a,&reg,1,id,4) ||
       id[0]!=0xcf || id[1]!=0x29 || id[2]!=0x75 || id[3]!=0x63 ||
       get(b,a,0x1a,&role) || get(b,a,0x1d,&cc) || get(b,a,0x1e,&power))return 0;
    /* Reject uninitialized/toggling/source/VCONN-only states. For DRP the
     * result bit selects Rd; fixed roles must expose Rd on the active pin.
     * Never interpret our own Rp setting as the partner's current offer. */
    if((power&0x50) || !(power&4) || (cc&0x20))return 0;
    unsigned c1=cc&3,c2=(cc>>2)&3;
    if((!c1)==(!c2))return 0; /* no partner or accessory/debug attachment */
    unsigned active=c1 ? c1:c2,term=c1 ? (role&3):((role>>2)&3);
    if(role&0x40){if(!(cc&0x10))return 0;}
    else if(term!=2)return 0;
    return active==3 ? 3000:active==2 ? 1500:500;
}
int lk_mt6375_poll_limits(const struct lk_power_bus *b,unsigned a,struct lk_battery_sample *s,int pumps_off,
    const struct lk_charge_limits *limits)
{
    unsigned ready,state,port,top,input;
    if(!b || !b->transfer || !s || !limits || limits->input_ma<100 || limits->input_ma>3225 ||
       limits->input_ma%25 || limits->charge_ma<300 || limits->charge_ma>3150 || limits->charge_ma%50 ||
       limits->derated_ma<300 || limits->derated_ma>limits->charge_ma || limits->derated_ma%50 ||
       limits->cool_decic<0 || limits->warm_decic>450 || limits->cool_decic>=limits->warm_decic ||
       get(b,a,0xe0,&ready) || get(b,a,0x34,&state) ||
       get(b,a,0x51,&port) || get(b,a,0x20,&top) || get(b,a,0x22,&input))return -1;
    s->external=(ready&1)!=0;s->charger_state=state&15;s->bc12_port=port&15;
    s->charger_top=top;s->charger_aicr=input;s->charger_enabled=(top&1)!=0;s->charging=0;
    /* Never turn an OTG source into a sink. Hardware fault and stale/invalid
     * gauge data must not be replaced with a fabricated temperature or SOC. */
    s->charge_inhibit=(!s->external ? LK_CHARGE_NO_INPUT:0) |
        (!pumps_off ? LK_CHARGE_PUMPS:0) |
        (s->temperature_decic<0 || s->temperature_decic>450 ? LK_CHARGE_TEMPERATURE:0) |
        (s->voltage_mv<2500 || s->voltage_mv>4350 ? LK_CHARGE_VOLTAGE:0) |
        (s->charger_state==8 ? LK_CHARGE_FAULT:0) |
        (s->charger_state==15 || (top&4) ? LK_CHARGE_OTG:0) | (top&64 ? LK_CHARGE_BATFET:0);
    /* CDP/DCP establish 1.5 A. Explicit Rp can offer more, but the board
     * still caps both input and cell current. Never promote unknown/SDP. */
    unsigned source=(s->bc12_port==14 || s->bc12_port==15) ? 1500:100;
    if((s->typec_current_ma==1500 || s->typec_current_ma==3000) && s->typec_current_ma>source)
        source=s->typec_current_ma;
    s->input_limit_ma=source<limits->input_ma ? source:limits->input_ma;
    s->charge_limit_ma=limits->charge_ma;
    if(s->temperature_decic<=limits->cool_decic || s->temperature_decic>=limits->warm_decic ||
       s->voltage_mv<3500)s->charge_limit_ma=limits->derated_ma;
    if(s->input_limit_ma<500 && s->charge_limit_ma>500)s->charge_limit_ma=500;
    if(s->charge_inhibit){
        int error=lk_mt6375_stop(b,a);
        if(!error){s->charger_enabled=0;s->charger_top&=~1U;}
        return error;
    }
    /* Disable before programming limits. 4.20 V ordinary buck only;
     * SDP/unknown ports remain at 100 mA input unless actual Type-C Rp permits
     * more. Read-only Rp recognition never enables PD/PPS or charge pumps.
     * Leave OVP, JEITA, battery protection and termination hardware enabled. */
    unsigned cv,cc,mivr;
    unsigned desired=2+(s->input_limit_ma-100)/25;
    unsigned desired_cc=s->charge_limit_ma/50;
    if(get(b,a,0x25,&cv) || get(b,a,0x26,&cc) || get(b,a,0x23,&mivr))return -1;
    if((input!=desired || (cv&127)!=30 || (cc&63)!=desired_cc || (mivr&127)!=5) && lk_mt6375_stop(b,a))return -1;
    if(update(b,a,0x22,0x7f,desired) ||
       /* Vendor init selects the verified software AICR instead of leaving
        * an inherited hardware ILIM-pin clamp in control. Program first. */
       update(b,a,0x22,0x80,0) ||
       /* Restore ordinary 4.4 V MIVR (corot primary charger default), not
        * firmware's possible 8 V fast-charge threshold on a 5 V source. */
       update(b,a,0x23,0x7f,5) ||
       update(b,a,0x25,0x7f,30) || update(b,a,0x26,0x3f,desired_cc) ||
       update(b,a,0x27,0xb0,0x80) || update(b,a,0x28,0xf2,0x22) ||
       update(b,a,0x2a,0xb,8) || update(b,a,0x20,0xb,3)){
        (void)lk_mt6375_stop(b,a);return -1;
    }
    /* WDT_RST is a self-clearing command bit: write it, do not demand that
     * readback retains the bit. The eight-second watchdog bounds lost polls. */
    unsigned wdt;if(get(b,a,0x2a,&wdt))return -1;
    unsigned char kick[2]={0x2a,(unsigned char)(wdt|4)};
    if(b->transfer(b->context,a,kick,2,0,0) || get(b,a,0x34,&state) ||
       get(b,a,0x20,&top) || get(b,a,0x22,&input))return -1;
    s->charger_state=state&15;
    s->charger_enabled=(top&1)!=0;s->charger_top=top;s->charger_aicr=input;
    /* Same state mapping as vendor to_psy_status(). Net battery current is a
     * separate measurement: system load must not hide active charger state. */
    s->charging=s->charger_enabled && s->charger_state>=2 && s->charger_state<=6;
    return 0;
}
int lk_mt6375_poll(const struct lk_power_bus *b,unsigned a,struct lk_battery_sample *s,int pumps_off)
{
    const struct lk_charge_limits conservative={500,500,500,100,400};
    return lk_mt6375_poll_limits(b,a,s,pumps_off,&conservative);
}
