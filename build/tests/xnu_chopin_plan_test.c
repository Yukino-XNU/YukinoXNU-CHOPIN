#include <platform/xnu_loader_chopin.h>
#include <stdio.h>
static unsigned p,f;
static void V(const char*n,int ok){if(ok){++p;printf("PASS  %s\n",n);}else{++f;printf("FAIL  %s\n",n);}}
int main(void){struct lk_chopin_xnu_plan q={.kernel_base=0x50000000,.load_size=0x400000,.page_size=16384,.args=0x51000000,.adt=0x51100000,.stack_top=0x58000000,.gicd=0xc000000,.gicr=0xc040000,.cpus=8};
V("16K CHOPIN plan valid",lk_chopin_xnu_plan_validate(&q)==0);
q.page_size=4096;V("4K rejected",lk_chopin_xnu_plan_validate(&q)<0);
q.page_size=16384;q.kernel_base=0x50001000;V("unaligned kernel rejected",lk_chopin_xnu_plan_validate(&q)<0);
printf("SUMMARY pass=%u fail=%u\n",p,f);return f?1:0;}
