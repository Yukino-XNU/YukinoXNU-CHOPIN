#include <lk/wifi_nvram.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
    unsigned char data[8192]={1,0,1,0,0xb8,0x44,0x33,0x22,0x11,0x66,'C','N'};
    data[257]=3;data[259]=1;data[260]=0;data[261]=8;
    data[262]=1;data[263]=100;data[365]=2;data[366]=200;
    struct lk_wifi_nvram n;assert(!lk_wifi_nvram_open(data,2048,&n));
    assert(n.tags==3 && n.used==568 && n.size==2048 && n.mac[0]==0xb8);
    unsigned char packet[1557];unsigned used=0;
    for(unsigned index=0;index<3;++index){
        memset(packet,0x5a,sizeof(packet));assert(!lk_wifi_nvram_packet(data,2048,index,42,packet,1556,&used));
        assert(used==1556 && packet[1556]==0x5a);
        assert(packet[0]==0x14 && packet[1]==6 && packet[3]==1 && packet[5]==0x40);
        assert(packet[32]==0xf4 && packet[33]==5 && packet[34]==0x2e && packet[37]==0xa0 && packet[39]==42 && packet[43]==6);
        assert(packet[52]==0 && packet[53]==0 && packet[54]==0xe0 && packet[55]==5);
        unsigned start=index==0 ? 0:index==1 ? 262:365;
        unsigned bytes=index==0 ? 262:index==1 ? 103:203;
        assert(!memcmp(packet+56,data+start,bytes));
        for(unsigned i=56+bytes;i<1556;++i)assert(!packet[i]);
    }
    assert(lk_wifi_nvram_packet(data,2048,3,1,packet,sizeof(packet),&used));
    assert(lk_wifi_nvram_packet(data,2048,0,256,packet,sizeof(packet),&used));
    assert(lk_wifi_nvram_packet(data,2048,0,1,packet,1555,&used));
    for(unsigned i=0;i<2048;++i)assert(lk_wifi_nvram_open(data,i,&n));
    const unsigned offsets[]={4,256,258,259,260,264,365,367};
    const unsigned values[]={1,1,0xff,2,0xff,0xff,1,0xff};
    for(unsigned i=0;i<sizeof(offsets)/sizeof(offsets[0]);++i){
        unsigned at=offsets[i];unsigned char save=data[at];data[at]=values[i];
        memset(&n,0x5a,sizeof(n));struct lk_wifi_nvram before=n;
        assert(lk_wifi_nvram_open(data,2048,&n));assert(!memcmp(&n,&before,sizeof(n)));data[at]=save;
    }
    memset(data+4,0,6);assert(lk_wifi_nvram_open(data,2048,&n));
    puts("Factory MAC, complete bounded NVRAM TLVs and literal unified fragments passed");return 0;
}
