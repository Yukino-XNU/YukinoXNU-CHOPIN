/* Same verified keypad/MT6363 wiring used by corot's LK menu. */
#include <lk/xnu_buttons.h>
#include <lk/xnu_pmif.h>
#include <libkern/libkern.h>
#include <pexpert/device_tree.h>
extern unsigned long ml_io_map(unsigned long,unsigned long);
static lk_uptr keypad;
static int pmic;
static int reg(DTEntry node,const char *name,lk_u64 base,lk_uptr *mapping)
{
    const void *p;unsigned n;lk_u64 pair[2];
    if(SecureDTGetProperty(node,name,&p,&n)!=kSuccess || n!=16)return -1;
    memcpy(pair,p,16);
    if(pair[0]!=base || pair[1]!=4096)return -1;
    if(mapping){*mapping=ml_io_map(base,4096);return *mapping ? 0:-1;}
    return yukino_pmif_open(pair[0],pair[1]);
}
int yukino_buttons_open(void)
{
    DTEntry node;const void *p;unsigned n;
    if(SecureDTLookupEntry(NULL,"/yukino-buttons",&node)!=kSuccess)return 0;
    if(SecureDTGetProperty(node,"compatible",&p,&n)!=kSuccess ||
       n!=sizeof("xiaomi,corot-keys") || memcmp(p,"xiaomi,corot-keys",n))return -1;
    if(reg(node,"keypad-reg",0x1c00e000,&keypad) ||
       !(*(volatile lk_u16 *)(keypad+0x24)&1))keypad=0;
    unsigned char id;
    if(!reg(node,"pmif-reg",0x1c804000,0) && !yukino_pmif_read(4,0xb,&id) && id==0x63)pmic=1;
    if(!keypad || !pmic)printf("YukinoXNU: buttons partial keypad=%u MT6363=%u\n",keypad!=0,pmic!=0);
    return keypad || pmic ? 1:-1;
}
int yukino_buttons_sample(unsigned *pressed)
{
    unsigned result=0;unsigned char state;
    if(!pressed || (!keypad && !pmic))return -1;
    if(keypad && !(*(volatile lk_u16 *)(keypad+4)&1))result|=4;
    if(pmic){
        if(yukino_pmif_read(4,0x1e,&state))return -1;
        if(!(state&2))result|=1;
        if(!(state&8))result|=2;
    }
    *pressed=result;return 0;
}
