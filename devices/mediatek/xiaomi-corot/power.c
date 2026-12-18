/* corot board wiring, verified against the captured stock FDT. */
#include <lk/xnu.h>
#include <lk/adt.h>
#include <lk/fdt.h>
#include <lk/memory.h>
static int same(const char *a,const char *b)
{while(*a && *a==*b){++a;++b;}return *a==*b;}
struct scan {unsigned bus,child,compatible,reg,disabled,found,phy_parent,phy_child,phy_reg,phy_disabled,phy_found;};
static int visit(const struct lk_fdt_event *e,void *arg)
{
    struct scan *s=arg;
    if(e->type==LK_FDT_NODE_BEGIN && e->depth==2){
        s->bus=same(e->name,"i2c@11f05000") ? 1:same(e->name,"i2c@11280000") ? 2:
            same(e->name,"i2c@11f02000") ? 3:same(e->name,"usb-phy0@11e40000") ? 4:0;
        s->phy_parent=0;
    }
    if(e->type==LK_FDT_PROPERTY && e->depth==2 && s->bus==4 &&
       same(e->name,"compatible") && e->size==sizeof("mediatek,xsphy") &&
       same((const char *)e->value,"mediatek,xsphy"))s->phy_parent=1;
    if(e->type==LK_FDT_NODE_BEGIN && e->depth==3){
        s->child=s->compatible=s->reg=s->disabled=0;
        s->phy_child=s->bus==4 && s->phy_parent && same(e->name,"usb2-phy0@11e40000");
        s->phy_reg=s->phy_disabled=0;
        if(s->bus==1 && same(e->name,"bq28z610@55"))s->child=1;
        if(s->bus==2 && same(e->name,"mt6375@34"))s->child=2;
        if(s->bus==3 && same(e->name,"sc8561_master@64"))s->child=3;
        if(s->bus==3 && same(e->name,"sc8561_slave@65"))s->child=4;
    }
    if(e->type==LK_FDT_PROPERTY && e->depth==3 && s->phy_child){
        const unsigned char expected[]={0,0,0,0,0x11,0xe4,0,0,0,0,0,0,0,0,4,0};
        if(same(e->name,"reg") && e->size==sizeof(expected)){
            unsigned i=0;while(i<sizeof(expected) && expected[i]==e->value[i])++i;
            s->phy_reg=i==sizeof(expected);
        }
        if(same(e->name,"status") && !(e->size==5 && same((const char *)e->value,"okay")))s->phy_disabled=1;
    }
    if(e->type==LK_FDT_NODE_END && e->depth==3 && s->phy_child){
        s->phy_found=s->phy_reg && !s->phy_disabled;s->phy_child=0;
    }
    if(e->type==LK_FDT_PROPERTY && e->depth==3 && s->child){
        const char *kinds[]={"bq28z610","mediatek,mt6375","sc8561_master","sc8561_slave"};
        if(same(e->name,"compatible") && e->size && e->value[e->size-1]==0 &&
           same((const char *)e->value,kinds[s->child-1]))s->compatible=1;
        const unsigned addresses[]={0x55,0x34,0x64,0x65};
        if(same(e->name,"reg") && e->size==4 && !e->value[0] && !e->value[1] &&
           !e->value[2] && e->value[3]==addresses[s->child-1])s->reg=1;
        if(same(e->name,"status") && !(e->size==5 && same((const char *)e->value,"okay")))s->disabled=1;
    }
    if(e->type==LK_FDT_NODE_END && e->depth==3 && s->child){
        if(s->compatible && s->reg==1 && !s->disabled)s->found|=1U<<(s->child-1);
        s->child=0;
    }
    return 0;
}
int lk_device_xnu_power(struct lk_adt_writer *,const struct lk_xnu_environment *);
int lk_device_xnu_power(struct lk_adt_writer *w,const struct lk_xnu_environment *env)
{
    struct scan scan={0};
    if(!env || lk_fdt_visit(env->tree,visit,&scan) || scan.found!=15)return 0;
    const lk_u64 controllers[]={0x11f05000,0x11280000,0x11f02000};
    for(unsigned i=0;i<3;++i){struct lk_memory_range ranges[2];
        struct lk_fdt_resource_request request={.compatible="mediatek,mt6983-i2c",
            .first_address=controllers[i],.ranges=ranges,.capacity=2};
        if(lk_fdt_identity_bus_resources(env->tree,"soc",&request) || request.count!=2 ||
           ranges[0].size!=4096)return 0;
    }
    /* Each tuple: controller, clock gate bank, gate bit, SCL, SDA, mux mode. */
    const lk_u32 resources[]={0x11f05000,0x11f06000,5,213,214,3,
        0x11280000,0x11281000,0,82,83,1,0x11f02000,0x11f06000,2,72,73,1};
    const lk_u64 phy[]={0x11e40000,0x400};
    return lk_adt_begin(w,"yukino-power") || lk_adt_string(w,"compatible","xiaomi,corot-power") ||
        lk_adt_property(w,"i2c-resources",resources,sizeof(resources)) ||
        (scan.phy_found && lk_adt_property(w,"bc12-phy",phy,sizeof(phy))) || lk_adt_end(w);
}
