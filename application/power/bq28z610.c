/* Register protocol from Xiaomi corot-t-oss bq28z610.c/.h.
 * Reads only: no unseal keys, calibration, flash or authentication commands.
 */
#include <lk/power.h>
#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
int lk_bq28z610_sample(const struct lk_power_bus *b,unsigned address,struct lk_battery_sample *out)
{
    static const unsigned char regs[10]={0x2c,6,8,0xc,0x14,0xa,0x10,0x12,0x3c,0x2a};
    unsigned v[10];
    if(!b || !b->transfer || !out)return -1;
    for(unsigned i=0;i<10;++i){
        unsigned char command=regs[i],data[2];
        if(b->transfer(b->context,address,&command,1,data,2))return -1;
        v[i]=data[0]|((unsigned)data[1]<<8);
    }
    struct lk_battery_sample s={0};
    s.soc=v[0]; s.temperature_decic=(int)v[1]-2730; s.voltage_mv=v[2];
    s.current_ma=(int)(v[3]&0x7fff)-(int)(v[3]&0x8000);
    s.average_ma=(int)(v[4]&0x7fff)-(int)(v[4]&0x8000);
    s.full=(v[5]&(1U<<5))!=0;
    s.remaining_mah=v[6]; s.full_mah=v[7]; s.design_mah=v[8]; s.cycles=v[9];
    if(s.soc>100 || s.voltage_mv<2000 || s.voltage_mv>5000 ||
       s.temperature_decic < -400 || s.temperature_decic>850 ||
       !s.full_mah || s.full_mah>20000 || !s.design_mah || s.design_mah>20000 ||
       s.remaining_mah>s.full_mah+s.full_mah/5)return -1;
    *out=s;return 0;
}
#if defined(__clang__)
#pragma clang attribute pop
#endif
