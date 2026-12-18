/* corot touch wiring from the captured FDT and Xiaomi corot-t-oss dtsi. */
#include <lk/xnu.h>
#include <lk/adt.h>
#include <lk/fdt.h>
int lk_device_xnu_touch(struct lk_adt_writer *,const struct lk_xnu_environment *);
int lk_device_xnu_touch(struct lk_adt_writer *w,const struct lk_xnu_environment *env)
{
    if(lk_adt_begin(w,"yukino-buttons") ||
       lk_adt_string(w,"compatible","xiaomi,corot-keys") ||
       lk_adt_u64_pair(w,"keypad-reg",0x1c00e000,0x1000) ||
       lk_adt_u64_pair(w,"pmif-reg",0x1c804000,0x1000) || lk_adt_end(w))return -1;
    struct lk_memory_range reg;
    struct lk_fdt_resource_request req={.compatible="mediatek,mt6985-spi",.first_address=0x11016000,.ranges=&reg,.capacity=1};
    if(!env || lk_fdt_identity_bus_resources(env->tree,"soc",&req) || req.count!=1 || reg.size!=0x100)return 0;
    const lk_u32 pins[]={3,8,164,165,166,167};
    const lk_u32 rails[]={5,0x1d23,0x1e35,4,0x1c23,0x1e19,13};
    const lk_u32 bounds[]={12200,27120};
    return lk_adt_begin(w,"yukino-touch") ||
        lk_adt_string(w,"compatible","mediatek,mt6985-goodix-spi") ||
        lk_adt_u64_pair(w,"reg",reg.base,reg.size) ||
        lk_adt_u64_pair(w,"gpio-reg",0x10005000,0x1000) ||
        lk_adt_u64_pair(w,"irq-iocfg",0x11f10000,0x1000) ||
        lk_adt_u64_pair(w,"spi-iocfg",0x11f20000,0x1000) ||
        lk_adt_u64_pair(w,"clock-reg",0x11036000,0x1000) ||
        lk_adt_u64_pair(w,"mux-reg",0x10000000,0x1000) ||
        lk_adt_u64_pair(w,"pmif-reg",0x1c804000,0x1000) ||
        lk_adt_property(w,"pins",pins,sizeof(pins)) ||
        lk_adt_property(w,"rails",rails,sizeof(rails)) ||
        lk_adt_property(w,"raw-bounds",bounds,sizeof(bounds)) || lk_adt_end(w);
}
