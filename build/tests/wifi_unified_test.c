#include <lk/wifi_runtime.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
static void u16(unsigned char *p,unsigned v){p[0]=v;p[1]=v>>8;}
static unsigned event(unsigned char *p)
{
    memset(p,0,128);u16(p,80);u16(p+2,0x3800);p[4]=0x43;p[5]=13;p[6]=2;u16(p+12,4);
    u16(p+16,5);u16(p+18,8);u16(p+20,0x6639);p[22]=1;
    u16(p+24,6);u16(p+26,28);u16(p+28,0x1234);u16(p+30,9);
    u16(p+52,7);u16(p+54,12);p[56]=2;p[57]=0x11;p[58]=0x22;p[59]=0x33;p[60]=0x44;p[61]=0x55;
    u16(p+64,8);u16(p+66,16);p[68]=1;p[69]=1;p[70]=1;p[71]=3;p[72]=2;p[79]=1;
    return 80;
}
static void bad(const unsigned char *p,unsigned bytes)
{
    struct lk_wifi_capability c,before;memset(&c,0x5a,sizeof(c));before=c;
    assert(lk_wifi_capability_result(p,bytes,&c));assert(!memcmp(&c,&before,sizeof(c)));
}
int main(void)
{
    unsigned char p[128],q[128];unsigned used=99;
    assert(!lk_wifi_basic_config_packet(p,sizeof(p),255,&used) && used==64);
    assert(p[34]==0x0b && p[39]==255 && p[43]==7 && p[52]==3 && p[54]==12);
    for(unsigned i=56;i<64;++i)assert(!p[i]);
    unsigned char mac[6]={0x02,0xaa,0x11,0x22,0x33,0x44};
    assert(!lk_wifi_device_packet(p,sizeof(p),0,mac,1,&used) && p[34]==1 && p[49]==255 && p[56]==1 && !memcmp(p+58,mac,6));
    assert(lk_wifi_device_packet(p,63,0,mac,1,&used));
    assert(lk_wifi_device_packet(p,sizeof(p),0,mac,2,&used));
    memset(q,0,20);u16(q,20);u16(q+2,0x3800);q[4]=1;q[5]=255;q[6]=2;q[12]=0x0b;
    lk_u32 status=99;
    assert(!lk_wifi_command_result(q,20,0x0b,255,&status) && !status);
    q[16]=7;assert(!lk_wifi_command_result(q,20,0x0b,255,&status) && status==7);
    for(unsigned i=0;i<20;++i)assert(lk_wifi_command_result(q,i,0x0b,255,&status));
    for(unsigned i=0;i<256;++i){
        if(i!=255)assert(lk_wifi_command_result(q,20,0x0b,i,&status));
        if(i!=0x0b)assert(lk_wifi_command_result(q,20,i,255,&status));
    }
    q[6]=6;assert(lk_wifi_command_result(q,20,0x0b,255,&status));q[6]=2;
    q[4]=0x43;assert(lk_wifi_command_result(q,20,0x0b,255,&status));
    assert(!lk_wifi_capability_packet(p,sizeof(p),13,&used) && used==56);
    const unsigned char expected[56]={0x38,0,0,1,0,0x40,0,0,
        [32]=24,[34]=0x0e,[37]=0xa0,[39]=13,[43]=2,[52]=3,[54]=4};
    assert(!memcmp(p,expected,56));used=99;assert(lk_wifi_capability_packet(p,55,13,&used) && used==99);
    assert(lk_wifi_capability_packet(p,sizeof(p),256,&used));
    unsigned size=event(p);struct lk_wifi_capability c;
    assert(!lk_wifi_capability_result(p,size,&c) && c.tags==4 && c.product==0x6639 && c.eco==1 && c.fw_version==0x1234 && c.fw_build==9);
    assert(c.mac_valid && c.mac[5]==0x55 && c.nss==2 && c.band5 && c.he && !c.eht);
    for(unsigned i=0;i<size;++i){memcpy(q,p,size);u16(q,i);bad(q,i);}
    memcpy(q,p,size);q[5]=0;q[6]=6;
    assert(!lk_wifi_capability_result(q,size,&c) && c.sequence==0 && c.unsolicited);
    for(unsigned i=0;i<65536;++i){memcpy(q,p,size);u16(q+18,i);
        if(i==8)assert(!lk_wifi_capability_result(q,size,&c));else bad(q,size);
    }
    memcpy(q,p,size);q[6]=0;bad(q,size);q[6]=6;assert(!lk_wifi_capability_result(q,size,&c) && c.unsolicited);
    memcpy(q,p,size);q[4]=0x44;bad(q,size);
    /* Runtime packed type follows the production 380f mask, not ROM values. */
    for(unsigned type=0;type<65536;++type){memcpy(q,p,size);u16(q+2,type);
        if((type&0x380f)==0x3800)assert(!lk_wifi_capability_result(q,size,&c));
        else bad(q,size);
    }
    memcpy(q,p,size);u16(q+12,0);bad(q,size);u16(q+12,65535);bad(q,size);
    memcpy(q,p,size);u16(q+64,7);bad(q,size); /* duplicate MAC tag */
    memcpy(q,p,size);q[72]=0;bad(q,size);
    memcpy(q,p,size);memset(q+56,0,6);assert(!lk_wifi_capability_result(q,size,&c) && !c.mac_valid);
    memcpy(q,p,size);q[56]=1;assert(!lk_wifi_capability_result(q,size,&c) && !c.mac_valid);
    /* Unknown firmware extensions are bounded and skipped, not invented caps. */
    memcpy(q,p,size);u16(q,84);u16(q+12,5);u16(q+80,0x99);u16(q+82,4);
    assert(!lk_wifi_capability_result(q,84,&c) && c.tags==5 && c.mac_valid);
    puts("Unified command wire, real MAC validity, bounded TLVs and transactional rejection passed");return 0;
}
