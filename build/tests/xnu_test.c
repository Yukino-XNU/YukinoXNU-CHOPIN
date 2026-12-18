#include <platform/xnu_chopin.h>
#include <stdio.h>
static unsigned p,f;static void V(const char*n,int ok){if(ok){++p;printf("PASS  %s\n",n);}else{++f;printf("FAIL  %s\n",n);}}
int main(void){struct lk_m23_layout l={.page_size=16384,.usable_base=0x40000000,.usable_size=0x8000000,.gicd=0x0C000000,.gicr=0x0C040000,.cpus=8};V("16K XNU layout valid",lk_m23_xnu_validate_layout(&l)==0);l.page_size=4096;V("4K Android page rejected",lk_m23_xnu_validate_layout(&l)<0);l.page_size=16384;l.usable_base=0x40001000;V("unaligned base rejected",lk_m23_xnu_validate_layout(&l)<0);struct lk_xnu_profile prof;V("profile builder",lk_m23_xnu_chopin_profile(&prof)==0&&prof.psci_method==1);printf("SUMMARY pass=%u fail=%u\n",p,f);return f?1:0;}
