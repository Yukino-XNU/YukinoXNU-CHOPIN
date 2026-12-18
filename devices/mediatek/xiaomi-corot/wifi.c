/* corot PCIe0 + MT6639 board descriptor. No hardware access in LK. */
#include <lk/adt.h>
#include <lk/xnu.h>
#include <lk/fdt.h>
#include <lk/memory_map.h>
#include <lk/endian.h>
#if __STDC_HOSTED__
/* The host-only ADT test has no linker payload section. */
#define PAYLOAD_ATTRIBUTE __attribute__((weak))
#else
#define PAYLOAD_ATTRIBUTE __attribute__((visibility("hidden")))
#endif
extern unsigned char __wifi_payload_start[] PAYLOAD_ATTRIBUTE;
extern unsigned char __wifi_payload_end[] PAYLOAD_ATTRIBUTE;
static int equal(const char *a,const char *b)
{while(*a && *a==*b){++a;++b;}return *a==*b;}
static int bytes(const unsigned char *p,const char *q,unsigned n)
{for(unsigned i=0;i<n;++i)if(p[i]!=(unsigned char)q[i])return 0;return 1;}
struct wiring {unsigned soc,pinctrl,selected,seen,pinmux,high,conn,compatible,radio;};
static int wiring(const struct lk_fdt_event *e,void *context)
{
    struct wiring *s=context;
    if(e->type==LK_FDT_NODE_BEGIN){
        if(e->depth==1)s->soc=equal(e->name,"soc");
        if(e->depth==2){s->pinctrl=s->soc && equal(e->name,"pinctrl");
            s->conn=s->soc && equal(e->name,"connv3@18000000");}
        if(e->depth==3){s->selected=0;s->pinmux=s->high=0;
            const char *names[]={"wf_rst_on","connsys-pin-pmic-en-set","connsys-pin-ext32k-en-set"};
            for(unsigned i=0;i<3;++i)if(s->pinctrl && equal(e->name,names[i])){
                if(s->seen&(1U<<i))return -1;
                s->seen|=1U<<i;s->selected=i+1;}
        }
    }else if(e->type==LK_FDT_PROPERTY){
        if(e->depth==2 && s->conn){
            if(equal(e->name,"compatible") && e->size==sizeof("mediatek,mt6985-connv3") &&
               bytes(e->value,"mediatek,mt6985-connv3",sizeof("mediatek,mt6985-connv3")))s->compatible=1;
            if(equal(e->name,"radio-support") && e->size>=5 && bytes(e->value,"wifi",5))s->radio=1;
        }
        if(e->depth==4 && s->selected){
            const unsigned pins[]={0xef00,0xf100,0x9f00};
            if(equal(e->name,"pinmux")){if(e->size!=4 || lk_read_be32(e->value)!=pins[s->selected-1])return -1;s->pinmux=1;}
            if(equal(e->name,"output-high")){if(e->size)return -1;s->high=1;}
            if(equal(e->name,"output-low"))return -1;
        }
    }else if(e->type==LK_FDT_NODE_END && e->depth==3 && s->selected){
        if(!s->pinmux || !s->high)return -1;
        s->selected=0;
    }
    return 0;
}
int lk_device_xnu_wifi(struct lk_adt_writer *,const struct lk_xnu_environment *);
int lk_device_xnu_wifi(struct lk_adt_writer *w,const struct lk_xnu_environment *env)
{
    if(!env || !env->tree)return 0;
    struct wiring board={0};
    if(lk_fdt_visit(env->tree,wiring,&board) || board.seen!=7 || !board.compatible || !board.radio)return 0;
    struct lk_memory_range range[2];
    struct lk_fdt_resource_request request={.compatible="mediatek,mt6985-pcie",
        .first_address=0x112f0000,.ranges=range,.capacity=2};
    if(lk_fdt_identity_bus_resources(env->tree,"soc",&request) || request.count!=1 || range[0].size!=0x4000)return 0;
    struct {const char *compatible;lk_u64 base;} roots[]={
        {"mediatek,mt6985-scpsys",0x1c001000},{"mediatek,mt6985-vlpcfg_bus",0x1c00c000},
        {"mediatek,mt6985-pextpcfg_ao",0x112e0000}};
    for(unsigned i=0;i<3;++i){lk_u32 count;
        if(lk_fdt_root_resources(env->tree,roots[i].compatible,roots[i].base,range,2,&count) ||
           count!=1 || range[0].size!=0x1000)return 0;
    }
    /* Banks: SPM,VLP,PEXTP,SRCLKEN_RC,SIF,CKM,MAC,GPIO. PCIe1 is absent. */
    const lk_u64 banks[]={0x1c001000,0x1000,0x1c00c000,0x1000,0x112e0000,0x1000,
        0x1c00d000,0x1000,0x11100000,0x1000,0x11110000,0x1000,
        0x112f0000,0x4000,0x10005000,0x1000};
    /* Captured wf_rst_on, connsys-pin-pmic-en-set, ext32k-en-set. */
    const lk_u32 pins[]={239,241,159};
    lk_uptr begin=(lk_uptr)__wifi_payload_start,end=(lk_uptr)__wifi_payload_end;
    /* iOS wifid's original _LimitLoadToDeviceTree requires the wlan node.
     * This describes our real MT6639, with no imported Apple register map. */
    return lk_adt_begin(w,"wlan") || lk_adt_string(w,"compatible","xiaomi,corot-mt6639") ||
        lk_adt_property(w,"registers",banks,sizeof(banks)) || lk_adt_property(w,"pins",pins,sizeof(pins)) ||
        (end>begin && lk_adt_u64_pair(w,"firmware",begin,end-begin)) || lk_adt_end(w);
}
