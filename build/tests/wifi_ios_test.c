#include <lk/wifi_ios.h>
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
static unsigned get(const unsigned char *p){return p[0]|(unsigned)p[1]<<8|(unsigned)p[2]<<16|(unsigned)p[3]<<24;}
static void media(void)
{
    unsigned char raw[50];
    for(unsigned size=0;size<50;++size){
        unsigned long cmd=0xc0006938UL|((unsigned long)size<<16);
        assert(lk_wifi_ios_media_size(cmd)==(size==40 || size==44 || size==48 ? size:0));
        assert(!lk_wifi_ios_media_size(cmd^0x80000000UL));
        if(size!=40 && size!=44 && size!=48)continue;
        assert(lk_wifi_ios_media_size(cmd+16)==size); /* extended media */
        memset(raw,0,sizeof(raw));unsigned char *p=raw+1;p[size]=0xa5;
        lk_u64 address=99;unsigned count=99;
        assert(!lk_wifi_ios_media(p,size,&address,&count) && !address && !count);
        assert(get(p+16)==0x80 && !get(p+20) && get(p+24)==1 && get(p+28)==0x80 && get(p+32)==1);
        assert(p[size]==0xa5 && !raw[0]);
        unsigned offset=size==48 ? 40:36;p[offset]=0x44;p[offset+3]=0x11;
        if(size!=40)p[offset+4]=2;
        p[32]=2;
        assert(!lk_wifi_ios_media(p,size,&address,&count) && count==4 && address==(size==40 ? 0x11000044ULL:0x211000044ULL));
        memset(p+32,0xff,4);unsigned char before[48];memcpy(before,p,size);
        assert(lk_wifi_ios_media(p,size,&address,&count)==22 && !memcmp(p,before,size));
    }
}
int main(void)
{
    media();
    _Static_assert(sizeof(struct lk_wifi_ios_request)==40,"ioctl request");
    _Static_assert(offsetof(struct lk_wifi_ios_request,data)==32,"user pointer");
    unsigned char p[512];unsigned used=99;
    struct lk_wifi_ios_state state={.enabled=1,.country={'C','N'}};
    const unsigned types[]={12,13,15,19,51,27},lengths[]={13,8,8,24,8,140};
    for(unsigned i=0;i<6;++i){
        for(unsigned cap=0;cap<lengths[i];++cap){memset(p,0xa5,sizeof(p));used=99;
            assert(lk_wifi_ios_get(&state,types[i],p,cap,&used)==22 && used==99 && p[0]==0xa5);}
        memset(p,0xa5,sizeof(p));assert(!lk_wifi_ios_get(&state,types[i],p,sizeof(p),&used) && used==lengths[i]);
        assert(get(p)==1 && p[used]==0xa5);
    }
    assert(!lk_wifi_ios_get(&state,12,p,13,&used));for(unsigned i=4;i<13;++i)assert(!p[i]);
    assert(!lk_wifi_ios_get(&state,27,p,sizeof(p),&used) && used==140 && get(p+4)==11);
    for(unsigned i=0;i<11;++i)assert(get(p+8+i*12)==1 && get(p+12+i*12)==i+1 && get(p+16+i*12)==10);
    assert(!lk_wifi_ios_get(&state,19,p,24,&used) && get(p+4)==1 && get(p+8)==1);
    unsigned enabled=99;assert(!lk_wifi_ios_power(p,24,&enabled) && enabled==1);
    for(unsigned size=0;size<24;++size)assert(lk_wifi_ios_power(p,size,&enabled)==22);
    p[4]=4;assert(lk_wifi_ios_power(p,24,&enabled)==22);p[4]=1;
    p[4]=4;p[12]=p[16]=p[20]=1;assert(!lk_wifi_ios_power(p,24,&enabled) && enabled==1);
    p[4]=1;p[12]=p[16]=p[20]=0;
    p[8]=2;assert(lk_wifi_ios_power(p,24,&enabled)==22);p[8]=0;
    assert(!lk_wifi_ios_power(p,24,&enabled) && !enabled);
    p[23]=1;assert(lk_wifi_ios_power(p,24,&enabled)==22);
    assert(lk_wifi_ios_get(&state,10,p,sizeof(p),&used)==45);
    assert(lk_wifi_ios_get(&state,20,p,sizeof(p),&used)==45);
    assert(lk_wifi_ios_get(&state,9,p,sizeof(p),&used)==6);
    puts("iOS16 ioctl layout, media40/44/48 bounds, inactive WiFi discovery, strict power requests passed");
}
