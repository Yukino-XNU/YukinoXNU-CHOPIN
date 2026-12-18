#include <lk/wifi_scan.h>
#include <lk/wifi_ios.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
static void put(unsigned char *p,unsigned v){for(unsigned i=0;i<4;++i)p[i]=v>>(8*i);}
static unsigned frame(unsigned char *p,unsigned groups)
{
    memset(p,0,4096);unsigned at=32;
    put(p+4,groups<<16);put(p+12,6<<8);
    const unsigned bits[]={8,1,2,4,16},sizes[]={16,16,16,16,96};
    for(unsigned i=0;i<5;++i)if(groups&bits[i]){
        if(bits[i]==4){p[at+12]=255;p[at+13]=120;}at+=sizes[i];}
    unsigned char *f=p+at;f[0]=0x80;f[16]=2;f[21]=0xaa;f[32]=100;f[34]=0x11;
    const unsigned char ie[]={0,4,'t','e','s','t',1,2,0x82,0x84,3,1,6,48,2,1,0};
    memcpy(f+36,ie,sizeof(ie));unsigned total=at+36+sizeof(ie);
    put(p,total|(2U<<27));return total;
}
int main(void)
{
    unsigned char p[8192],encoded[1165];unsigned used=0,channels=0;
    assert(!lk_wifi_scan_packet(p,sizeof(p),255,&used) && used==120);
    assert(p[34]==0x16 && p[39]==255 && p[43]==6 && p[48]==255 && p[56]==0 && p[57]==0);
    for(unsigned i=0;i<11;++i)assert(p[96+2*i]==1 && p[97+2*i]==i+1);
    assert(lk_wifi_scan_packet(p,119,0,&used));assert(lk_wifi_scan_packet(p,sizeof(p),256,&used));
    memset(p,0xa5,sizeof(p));assert(!lk_wifi_scan_cancel_packet(p,sizeof(p),4,255,&used) && used==60);
    assert(p[32]==28 && p[34]==0x16 && p[39]==4 && p[43]==6 && p[48]==255 &&
           p[52]==2 && p[54]==8 && !p[56] && p[60]==0xa5);
    for(unsigned n=0;n<60;++n)assert(lk_wifi_scan_cancel_packet(p,n,4,255,&used));
    assert(lk_wifi_scan_cancel_packet(p,sizeof(p),256,0,&used));
    assert(lk_wifi_scan_cancel_packet(p,sizeof(p),0,256,&used));
    /* Every optional RXD group combination, exact 32-byte fixed descriptor,
     * bad lengths/IEs/FCS, and transactional rejection under sanitizers. */
    for(unsigned groups=0;groups<32;++groups){
        unsigned bytes=frame(p,groups);struct lk_wifi_bss b,old;
        assert(!lk_wifi_scan_frame(p,bytes,&b));
        assert(b.channel==6 && b.ssid_bytes==4 && !memcmp(b.ssid,"test",4) && b.bssid[5]==0xaa);
        assert(b.rssi==(groups&4 ? -50:-127) && b.interval==100 && b.capability==0x11);
        assert(b.rate_count==2 && b.rates[0]==2 && b.rates[1]==4);
        /* Keep basic-rate bits in the raw IE, clear them in the iOS rate list. */
        assert(b.ies[8]==0x82 && b.ies[9]==0x84);
        memset(encoded,0xa5,sizeof(encoded));assert(!lk_wifi_scan_ios(&b,encoded,1164,&used));
        assert(used==1164 && encoded[1164]==0xa5 && encoded[96]==4 && encoded[22]==(unsigned char)b.rssi);
        assert(encoded[28]==2 && encoded[33]==0xaa && encoded[138]==17 && encoded[140]==0);
        for(unsigned n=0;n<1164;++n)assert(lk_wifi_scan_ios(&b,encoded,n,&used)==22);
        for(unsigned n=0;n<bytes;++n){memset(&old,0xa5,sizeof(old));b=old;
            assert(lk_wifi_scan_frame(p,n,&b) && !memcmp(&old,&b,sizeof(b)));}
        put(p+12,(6<<8)|(1U<<24));assert(lk_wifi_scan_frame(p,bytes,&b));put(p+12,6<<8);
        /* Same raw-management status semantics as AP authentication. Scan
         * used to discard every otherwise valid beacon carrying CLM. */
        put(p+4,(groups<<16)|(1U<<24));put(p+8,1U<<25);
        assert(!lk_wifi_scan_frame(p,bytes,&b) && b.channel==6);
        put(p+4,(groups<<16)|(1U<<25));assert(lk_wifi_scan_frame(p,bytes,&b));
        put(p+4,groups<<16);put(p+8,1U<<23);assert(lk_wifi_scan_frame(p,bytes,&b));
        put(p+8,0);
        unsigned head=32;const unsigned lengths[]={16,16,16,16,96};
        for(unsigned i=0;i<5;++i)if(groups&(1U<<i))head+=lengths[i];
        p[head+1]=0x40;assert(lk_wifi_scan_frame(p,bytes,&b));p[head+1]=0;
        p[head+22]=1;assert(lk_wifi_scan_frame(p,bytes,&b));p[head+22]=0;
        /* Header offsets are descriptor metadata, not an extra IE prefix. */
        memmove(p+head+2,p+head,bytes-head);put(p,(bytes+2)|(2U<<27));put(p+8,1U<<13);
        assert(!lk_wifi_scan_frame(p,bytes+2,&b) && b.ssid_bytes==4);
        bytes=frame(p,groups);
        p[bytes-1]=99; /* valid opaque RSN byte */assert(!lk_wifi_scan_frame(p,bytes,&b));
        p[bytes-3]=20;assert(lk_wifi_scan_frame(p,bytes,&b));
    }
    memset(p,0,28);put(p,28|0x38000000);p[4]=14;p[6]=6;p[12]=255;p[18]=12;p[20]=11;
    assert(!lk_wifi_scan_done(p,28,255,&channels) && channels==11);
    assert(lk_wifi_scan_done(p,28,0,&channels)==1);p[18]=255;assert(lk_wifi_scan_done(p,28,255,&channels)==-5);
    p[4]=11;assert(lk_wifi_scan_done(p,28,255,&channels)==1);
    memset(p,0,sizeof(p));put(p,1);p[52]=1;
    assert(!lk_wifi_ios_scan(p,5456));assert(lk_wifi_ios_scan(p,512)==22);
    put(p+68,400);for(unsigned i=0;i<400;++i){put(p+72+i*12,1);put(p+76+i*12,6);}
    assert(!lk_wifi_ios_scan(p,5456));put(p+68,401);assert(lk_wifi_ios_scan(p,5456)==22);
    put(p+68,1);put(p+76,256);assert(lk_wifi_ios_scan(p,5456)==22);
    puts("Passive scan wire, shared raw-management CLM/LLC validation, integrity/fragment isolation, all RXD groups/offsets, iOS5456/1164 ABI passed");
}
