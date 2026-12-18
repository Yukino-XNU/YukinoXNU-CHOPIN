#include <lk/xnu_power.h>
#include <pexpert/device_tree.h>
#include <libkern/libkern.h>
static struct lk_power_bus gauge,charger,pumps;
extern unsigned long ml_io_map(unsigned long,unsigned long);
static int ready,bc_attached;
static lk_uptr phy;
static lk_u32 phy_bc_original;
/* Main-charger defaults are 1.5 A in corot's mtk-charger node. Keep CV4.2V
 * and derate more conservatively than its pump/FFC JEITA tables. No PPS. */
static const struct lk_charge_limits charge_limits={1500,1500,500,100,400};
/* No USB data controller is registered in this board profile. Own only the
 * BC11 routing bit used by xsphy set_mode_ext(BC11_SW_SET/CLR), not PHY power,
 * calibration, clocks or Type-C source/PD state. Restore inherited routing on
 * detach. Physical resource must first match the captured board descriptor. */
static int bc12(int attached)
{
    if(attached==bc_attached)return 0;
    if(!phy)return -1;
    volatile lk_u32 *acr6=(volatile lk_u32 *)(phy+0x318);
    if(lk_mt6375_bc12(&charger,0x34,0))return -1;
    lk_u32 old=*acr6;if(old==0xffffffffU)return -1;
    *acr6=(old&~(1U<<23))|(attached ? 1U<<23:phy_bc_original);
    __asm__ volatile("dsb osh":::"memory");
    if((*acr6&(1U<<23))!=(attached ? 1U<<23:phy_bc_original))return -1;
    if(attached && lk_mt6375_bc12(&charger,0x34,1)){
        *acr6=(*acr6&~(1U<<23))|phy_bc_original;__asm__ volatile("dsb osh":::"memory");return -1;
    }
    bc_attached=attached;return 0;
}
static int pumps_off(void)
{
    for(unsigned a=0x64;a<=0x65;++a){
        unsigned char id_reg=0x6e,id;
        if(pumps.transfer(pumps.context,a,&id_reg,1,&id,1) || id!=0x61)return -1;
        unsigned char reg=0xb,value,check;
        if(pumps.transfer(pumps.context,a,&reg,1,&value,1))return -1;
        if(value&0x80){
            unsigned char data[2]={reg,(unsigned char)(value&0x7f)};
            if(pumps.transfer(pumps.context,a,data,2,0,0) ||
               pumps.transfer(pumps.context,a,&reg,1,&check,1) || (check&0x80))return -1;
        }
    }
    return 0;
}
int yukino_power_open(void)
{
    DTEntry node;const void *p;unsigned n;lk_u32 resources[18];
    if(ready)return 0;
    if(SecureDTLookupEntry(NULL,"/yukino-power",&node)!=kSuccess)return 1;
    if(SecureDTGetProperty(node,"compatible",&p,&n)!=kSuccess ||
       n!=sizeof("xiaomi,corot-power") || memcmp(p,"xiaomi,corot-power",n))return -1;
    if(SecureDTGetProperty(node,"i2c-resources",&p,&n)!=kSuccess || n!=sizeof(resources))return -1;
    memcpy(resources,p,n);
    const lk_u32 expected[]={0x11f05000,0x11f06000,5,213,214,3,
        0x11280000,0x11281000,0,82,83,1,0x11f02000,0x11f06000,2,72,73,1};
    if(memcmp(resources,expected,n))return -1;
    struct lk_power_bus *buses[]={&gauge,&charger,&pumps};
    for(unsigned i=0;i<3;++i){lk_u32 *r=resources+6*i;
        if(yukino_i2c_open(i,r[0],r[1],r[2],r[3],r[4],r[5],buses[i])){
            printf("YukinoXNU: power I2C open failed bus=%u\n",i);return -1;
        }
    }
    if(lk_mt6375_identify(&charger,0x34))return -1;
    /* Do not consume a stale bootloader BC result as our detection cycle. */
    if(lk_mt6375_bc12(&charger,0x34,0))return -1;
    if(SecureDTGetProperty(node,"bc12-phy",&p,&n)==kSuccess && n==2*sizeof(lk_u64)){
        lk_u64 r[2];memcpy(r,p,n);
        if(r[0]==0x11e40000 && r[1]==0x400){
            phy=ml_io_map(r[0],4096);
            if(phy)phy_bc_original=*(volatile lk_u32 *)(phy+0x318)&(1U<<23);
        }
    }
    struct lk_battery_sample s;
    if(lk_bq28z610_sample(&gauge,0x55,&s)){
        (void)pumps_off();(void)lk_mt6375_stop(&charger,0x34);return -1;
    }
    ready=1;return 0;
}
int yukino_power_sample(struct lk_battery_sample *s)
{
    if(!ready || !s)return -1;
    if(lk_bq28z610_sample(&gauge,0x55,s)){
        (void)pumps_off();(void)lk_mt6375_stop(&charger,0x34);return -1;
    }
    s->typec_current_ma=lk_mt6375_typec_current(&charger,0x4e);
    if(lk_mt6375_poll_limits(&charger,0x34,s,pumps_off()==0,&charge_limits)){
        (void)lk_mt6375_stop(&charger,0x34);return -1;
    }
    /* Detection completes asynchronously in hardware. Polling at 2 seconds
     * keeps 100 mA until a real CDP/DCP result or explicit Rp is available. */
    if(bc12(s->external && !(s->charge_inhibit&LK_CHARGE_OTG))){
        static unsigned warnings;
        if(warnings++<3)printf("YukinoXNU: BC1.2 route/detection unavailable; input remains source-limited\n");
    }
    return 0;
}
