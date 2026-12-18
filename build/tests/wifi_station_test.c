#include <lk/wifi_station.h>
#include <lk/wifi_ios.h>
#include <lk/wifi_runtime.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned u16(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
static unsigned u32(const unsigned char *p){return u16(p)|u16(p+2)<<16;}
static void put(unsigned char *p,unsigned x){p[0]=x;p[1]=x>>8;p[2]=x>>16;p[3]=x>>24;}
static unsigned unhex(const char *hex,unsigned char *out)
{unsigned n=0,v;while(*hex){assert(sscanf(hex,"%2x",&v)==1);out[n++]=v;hex+=2;}return n;}
static const unsigned char mac[]={2,0,0,0,0,1},apmac[]={2,0,0,0,0,2};
static unsigned char rsnie[]={0x30,0x14,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};
struct model {
    unsigned commands[32],count,tx,bytes,management,protect,status,run,received;
    unsigned char frame[1800],command[256];
};
static int cmd(void *ctx,const struct lk_wifi_station *s,unsigned which,unsigned seq)
{
    struct model *m=ctx;unsigned n;assert(m->count<32);m->commands[m->count++]=which;
    assert(!lk_wifi_station_command_packet(s,which,seq,m->command,sizeof(m->command),&n));
    assert((u32(m->command)&65535)==n && u16(m->command+32)==n-32);
    for(unsigned at=(m->command[34]==3 ? 56:52);at<n;){
        assert(u16(m->command+at+2)>=4 && u16(m->command+at+2)<=n-at);at+=u16(m->command+at+2);}
    return 0;
}
static int tx(void *ctx,const void *data,unsigned n,int mgmt,int protect)
{
    struct model *m=ctx;assert(n<=sizeof(m->frame));memcpy(m->frame,data,n);
    m->bytes=n;m->management=mgmt;m->protect=protect;++m->tx;return 0;
}
static int random_bytes(void *ctx,void *out,unsigned n)
{(void)ctx;for(unsigned i=0;i<n;++i)((unsigned char *)out)[i]=64+i;return 0;}
static void status(void *ctx,const struct lk_wifi_station_status *s)
{struct model *m=ctx;++m->status;if(s->phase==LK_WIFI_STA_RUN){++m->run;assert(s->result==1);}}
static void input(void *ctx,const void *p,unsigned n)
{struct model *m=ctx;assert(n==60 && ((const unsigned char *)p)[12]==8);++m->received;}
static struct lk_wifi_bss ap(int secure)
{
    struct lk_wifi_bss a={.channel=6,.ssid_bytes=3,.interval=100,.capability=1,.rssi=-42};
    memcpy(a.bssid,apmac,6);memcpy(a.ssid,"AP1",3);
    unsigned char ies[]={0,3,'A','P','1',1,4,0x82,0x84,0x8b,0x96};memcpy(a.ies,ies,sizeof(ies));a.ie_bytes=sizeof(ies);
    if(secure){memcpy(a.ies+a.ie_bytes,rsnie,sizeof(rsnie));a.ie_bytes+=sizeof(rsnie);a.capability|=16;}
    return a;
}
static struct lk_wifi_join join(int secure)
{
    struct lk_wifi_join j={.ssid_bytes=3};memcpy(j.ssid,"AP1",3);memcpy(j.bssid,apmac,6);
    if(secure){j.auth_upper=8;j.pmk_bytes=32;j.rsn_bytes=sizeof(rsnie);memcpy(j.rsn,rsnie,sizeof(rsnie));
        for(unsigned i=0;i<32;++i)j.pmk[i]=i;}
    return j;
}
static void ack(struct lk_wifi_station *s)
{
    unsigned char p[20]={20,0,0,0x38,1,0,2};p[5]=s->sequence;
    unsigned c=s->pending-1;p[12]=(c==LK_WIFI_STA_BSS || c==LK_WIFI_STA_CONNECTED || c==LK_WIFI_STA_PORT_OPEN) ? 2:3;
    assert(s->pending && !lk_wifi_station_event(s,p,sizeof(p),s->now+1));
}
static void start(struct lk_wifi_station *s,struct model *m,int secure)
{
    memset(m,0,sizeof(*m));memset(s,0,sizeof(*s));struct lk_wifi_bss a=ap(secure);struct lk_wifi_join j=join(secure);
    const struct lk_wifi_station_io io={m,cmd,tx,random_bytes,status,input};
    assert(!lk_wifi_station_begin(s,&io,mac,&j,&a,100));assert(!m->run && !m->tx);
    assert(m->commands[0]==LK_WIFI_STA_BSS);assert(m->command[52+25]==6);
    assert(u16(m->command+52+26)==254 && m->command[52+4]==1 && m->command[64]==1 && m->command[83]==0);
    ack(s);assert(m->commands[1]==LK_WIFI_STA_PEER);ack(s);
    assert(s->status.phase==LK_WIFI_STA_CHANNEL && !m->run && !m->tx);
    assert(m->command[34]==0x27 && m->command[43]==7 && u16(m->command+54)==24);
    assert(m->command[58]==6 && m->command[60]==1 && u32(m->command+68)==5000 && m->command[72]==255);
    unsigned char grant[36]={36,0,0,0x38,0x27,0,6};grant[18]=20;grant[21]=s->token;grant[23]=6;grant[25]=1;
    ++grant[21];assert(lk_wifi_station_event(s,grant,sizeof(grant),200)==1 && !m->tx);--grant[21];
    assert(!lk_wifi_station_event(s,grant,sizeof(grant),200));assert(m->tx==1 && m->management && m->frame[0]==0xb0);
}
static void channel(void)
{
    /* No invented grant: ACK only confirms the firmware accepted CID27.
     * Exercise the actual asynchronous order and retain the failing stage. */
    for(unsigned mode=0;mode<4;++mode){
        struct model m={0};struct lk_wifi_station s={0};
        struct lk_wifi_bss a=ap(0);struct lk_wifi_join j=join(0);
        const struct lk_wifi_station_io io={&m,cmd,tx,random_bytes,status,input};
        assert(!lk_wifi_station_begin(&s,&io,mac,&j,&a,100));ack(&s);ack(&s);
        unsigned char reply[20]={20,0,0,0x38,1,0,2};reply[5]=s.sequence;reply[12]=0x27;
        if(mode==0)reply[5]--; /* another command's result cannot count */
        if(mode==1)reply[16]=1; /* firmware rejection is not a timeout */
        int e=lk_wifi_station_event(&s,reply,sizeof(reply),200);
        assert(!m.tx && !m.run);
        if(mode==1){assert(e==-7 && s.status.channel_ack==2 && s.status.channel_firmware_status==1);}
        else {
            assert(e==(mode==0 ? 1:0) && s.status.channel_ack==(mode==0 ? 0:1));
            assert(s.status.phase==LK_WIFI_STA_CHANNEL && s.pending==LK_WIFI_STA_CH_REQUEST+1);
            if(mode==3){
                unsigned char grant[36]={36,0,0,0x38,0x27,0,6};grant[18]=20;grant[21]=s.token;grant[23]=6;grant[25]=1;
                assert(!lk_wifi_station_event(&s,grant,sizeof(grant),300));
                assert(s.status.channel_grant==1 && s.status.phase==LK_WIFI_STA_AUTH && m.tx==1);
                /* A late ACK cannot restart authentication or clear its timer. */
                assert(lk_wifi_station_event(&s,reply,sizeof(reply),400)==1 && m.tx==1);
                continue;
            }
            lk_wifi_station_tick(&s,3000200);
            assert(s.status.error==-3 && s.status.channel_grant==0);
        }
        assert(s.status.failed_phase==LK_WIFI_STA_CHANNEL && s.status.failed_command==LK_WIFI_STA_CH_REQUEST+1);
        unsigned saved=s.status.channel_ack;lk_wifi_station_disconnect(&s,0);
        assert(s.status.channel_ack==saved);
    }
}
static void calibration(void)
{
    unsigned char p[1085];unsigned used=999;
    for(unsigned n=0;n<1084;++n){memset(p,0xa5,sizeof(p));
        assert(lk_wifi_calibration_packet(p,n,17,&used)==-1 && used==999 && p[0]==0xa5);}
    memset(p,0xa5,sizeof(p));assert(!lk_wifi_calibration_packet(p,1084,17,&used) && used==1084 && p[1084]==0xa5);
    /* Pinned vendor ABI: fixed12-byte EFUSE body header+1024-byte zero
     * content, source=eFuse0/whole1/count0, acknowledged UNI CID0x2d. */
    assert(u32(p)==(1084U|(2U<<23)) && u16(p+32)==1052 && u16(p+34)==0x2d);
    assert(p[39]==17 && p[43]==7 && !u32(p+48) && u16(p+52)==2 && u16(p+54)==1032);
    assert(p[56]==0 && p[57]==1 && !u16(p+58));
    for(unsigned i=60;i<1084;++i)assert(!p[i]);
}
static void activation(void)
{
    unsigned char p[256];unsigned used;const unsigned char country[]={'C','N'},world[]={0,0},bad[]={'C',0};
    for(unsigned seq=0;seq<256;++seq){
        assert(!lk_wifi_domain_packet(p,sizeof(p),seq,country,&used) && used==152);
        assert(u16(p+34)==0x15 && p[39]==seq && u32(p+48)==0x4e43 && p[52]==1 && p[53]==1 && p[54]==1);
        assert(u16(p+56)==2 && u16(p+58)==96 && p[60]==11 && !p[61] && !p[62]);
        for(unsigned i=0;i<11;++i){assert(u16(p+64+i*8)==i+1 && !u32(p+68+i*8));}
        assert(!lk_wifi_rx_filter_packet(p,sizeof(p),seq,&used) && used==60);
        assert(p[34]==8 && p[48]==254 && u16(p+52)==2 && u16(p+54)==8 && u32(p+56)==13);
        for(unsigned active=0;active<2;++active){
            assert(!lk_wifi_bss_packet(p,sizeof(p),seq,mac,active,&used) && used==100);
            assert(p[34]==2 && p[56]==active && p[59]==255 && u32(p+60)==0x10001 && p[64]==1);
            assert(u16(p+78)==254 && p[83]==0); /* BSS MLD link0 = DEVINFO link0. */
            assert(u16(p+84)==0x1a && p[88]==255 && !memcmp(p+90,mac,6) && p[96]==255 && p[97]==255);
        }
    }
    assert(!lk_wifi_domain_packet(p,sizeof(p),0,world,&used) && u16(p+48)==0x3030);
    assert(lk_wifi_domain_packet(p,sizeof(p),0,bad,&used)==-1);
    for(unsigned cap=0;cap<152;++cap)assert(lk_wifi_domain_packet(p,cap,0,country,&used)==-1);
    for(unsigned cap=0;cap<100;++cap)assert(lk_wifi_bss_packet(p,cap,0,mac,1,&used)==-1);
    for(unsigned cap=0;cap<60;++cap)assert(lk_wifi_rx_filter_packet(p,cap,0,&used)==-1);
}
static unsigned raw(unsigned char *out,const void *frame,unsigned bytes,int ethernet,int encrypted,unsigned pn)
{
    unsigned header=encrypted ? 48:32;memset(out,0,header);put(out,(header+bytes)|(2U<<27));
    put(out+4,(encrypted ? 1U<<16:0)|LK_WIFI_WLAN_AP);put(out+8,(ethernet ? 128:0)|(encrypted ? 4U<<16:0));
    if(encrypted)out[32]=pn;memcpy(out+header,frame,bytes);return header+bytes;
}
static void reply(struct lk_wifi_station *s,unsigned type)
{
    unsigned char frame[30]={0},packet[128];frame[0]=type;memcpy(frame+4,mac,6);memcpy(frame+10,apmac,6);memcpy(frame+16,apmac,6);
    if(type==0xb0)frame[26]=2;else {frame[28]=7;frame[29]=0xc0;}
    unsigned bytes=raw(packet,frame,30,0,0,0);assert(!lk_wifi_station_receive(s,packet,bytes,s->now+1));
}
static void associate(struct lk_wifi_station *s,struct model *m,int secure)
{
    start(s,m,secure);reply(s,0xb0);assert(m->commands[3]==LK_WIFI_STA_PEER_AUTH);ack(s);
    assert(m->management && m->frame[0]==0);reply(s,0x10);assert(!m->run && m->commands[4]==LK_WIFI_STA_PEER_ASSOC);
    ack(s);assert(m->commands[m->count-1]==LK_WIFI_STA_CONNECTED && m->command[64]==0);
    ack(s);assert(!m->run);
    if(!secure){assert(s->pending==LK_WIFI_STA_PORT_OPEN+1 && m->command[64]==0);ack(s);assert(m->run==1);}
    else assert(s->status.phase==LK_WIFI_STA_KEYS);
}
static void crypto(void)
{
    unsigned char expected[128],actual[128],key[32],data[32];memset(key,0x0b,20);
    lk_wifi_wpa_hmac(key,20,"Hi There",8,actual);
    unhex("b617318655057264e28bc0b6fb378c8ef146be00",expected);assert(!memcmp(actual,expected,20));
    unsigned char an[32],sn[32];for(unsigned i=0;i<32;++i){key[i]=i;an[i]=32+i;sn[i]=64+i;}
    lk_wifi_wpa_ptk(key,mac,apmac,an,sn,actual);
    /* Independent Python hmac oracle, not generated by the implementation. */
    unhex("9be6b07c0c18ae4392b1831fa7b4c47113691431e82fe693967325c35c5547178ec6663d093eb76401bdfc7763646499377110960ffa0bb067ad93a5aefbc393",expected);
    assert(!memcmp(actual,expected,64));
    /* RFC3394 section4.1 known answer. */
    for(unsigned i=0;i<16;++i)key[i]=i;
    unsigned n=unhex("1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5",data),used=sizeof(actual);
    assert(!lk_wifi_wpa_unwrap(key,data,n,actual,&used) && used==16);
    unhex("00112233445566778899aabbccddeeff",expected);assert(!memcmp(actual,expected,16));
    data[0]^=1;memset(actual,0xa5,sizeof(actual));used=sizeof(actual);
    assert(lk_wifi_wpa_unwrap(key,data,n,actual,&used) && !used && actual[0]==0xa5);
}
static void ios(void)
{
    unsigned char p[592]={0};put(p,1);p[4]=2;p[6]=1;p[8]=8;put(p+12,3);memcpy(p+16,"AP1",3);memcpy(p+48,apmac,6);
    put(p+56,1);put(p+60,32);put(p+64,6);for(unsigned i=0;i<32;++i)p[72+i]=i;
    p[204]=sizeof(rsnie);memcpy(p+206,rsnie,sizeof(rsnie));struct lk_wifi_join j={0};
    for(unsigned i=0;i<sizeof(p);++i)assert(lk_wifi_ios_join(p,i,&j)==22);
    assert(!lk_wifi_ios_join(p,sizeof(p),&j) && j.auth_upper==8 && j.pmk_bytes==32 && j.pmk[31]==31);
    put(p+64,10);put(p+60,12);put(p+468,32);memcpy(p+472,p+72,32);
    assert(!lk_wifi_ios_join(p,sizeof(p),&j) && j.pmk[31]==31);
    put(p+468,0);assert(lk_wifi_ios_join(p,sizeof(p),&j)==45);put(p+468,32);
    p[8]=0x10;assert(lk_wifi_ios_join(p,sizeof(p),&j)==45);
}
static void wpa(void)
{
    struct lk_wifi_station s;struct model m;associate(&s,&m,1);
    unsigned char p[1024],frame[800]={0};memcpy(frame,mac,6);memcpy(frame+6,apmac,6);frame[12]=0x88;frame[13]=0x8e;
    unsigned char *e=frame+14;e[0]=2;e[1]=3;e[3]=95;e[4]=2;e[6]=0x8a;e[8]=16;e[16]=1;
    for(unsigned i=0;i<32;++i)e[17+i]=32+i;
    unsigned n=raw(p,frame,113,1,0,0);assert(!lk_wifi_station_receive(&s,p,n,1000));assert(s.handshake==2 && !m.run);
    assert(m.bytes==14+99+sizeof(rsnie) && !m.management && m.frame[19]==1 && m.frame[20]==10);
    unsigned char m2[512];memcpy(m2,m.frame,m.bytes);unsigned m2n=m.bytes;
    assert(!lk_wifi_station_receive(&s,p,n,1100) && m.bytes==m2n && !memcmp(m2,m.frame,m2n));
    unsigned ebytes=unhex("020300970213ca00100000000000000002202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f0000000000000000000000000000000000000000000000000000000000000000a3d85f35cfc474c70473c264057873b200389390141e218029582e7b6e927b2cd4e9e67e1cacdebe237bc48b18366e8a828402a1f67d01c21fdc4464c81f40bffd45d3c955cc951f00b8",e);
    /* M3 was wrapped and signed using cryptography AES keywrap + Python hmac. */
    e[81]^=1;n=raw(p,frame,14+ebytes,1,0,0);unsigned commands=m.count;
    assert(lk_wifi_station_receive(&s,p,n,1200)<0 && m.count==commands && !m.run);e[81]^=1;
    n=raw(p,frame,14+ebytes,1,0,0);assert(!lk_wifi_station_receive(&s,p,n,1300));
    assert(s.status.phase==LK_WIFI_STA_INSTALL && m.commands[m.count-1]==LK_WIFI_STA_PAIRWISE_KEY && !m.run);
    commands=m.count;assert(!lk_wifi_station_receive(&s,p,n,1400) && m.count==commands);
    ack(&s);assert(m.commands[m.count-1]==LK_WIFI_STA_GROUP_KEY);ack(&s);ack(&s);
    assert(s.status.phase==LK_WIFI_STA_RUN && m.run==1 && s.keys_installed && m.bytes==113);
    commands=m.count;unsigned sent=m.tx;assert(!lk_wifi_station_receive(&s,p,n,1500));assert(m.count==commands && m.tx==sent+1);
    unsigned char ether[60]={0};memcpy(ether,mac,6);memcpy(ether+6,apmac,6);ether[12]=8;
    n=raw(p,ether,sizeof(ether),1,0,0);assert(lk_wifi_station_receive(&s,p,n,2000)<0 && !m.received);
    n=raw(p,ether,sizeof(ether),1,1,1);assert(!lk_wifi_station_receive(&s,p,n,2100) && m.received==1);
    assert(lk_wifi_station_receive(&s,p,n,2200)<0 && m.received==1);
    p[32]=2;assert(!lk_wifi_station_receive(&s,p,n,2300) && m.received==2);
    memcpy(ether,apmac,6);memcpy(ether+6,mac,6);assert(!lk_wifi_station_output(&s,ether,sizeof(ether)) && m.protect);
    lk_wifi_station_disconnect(&s,0);assert(s.status.phase==LK_WIFI_STA_DISCONNECTING);
    lk_wifi_station_tick(&s,s.deadline);assert(s.status.phase==LK_WIFI_STA_DOWN);
    for(unsigned i=0;i<32;++i)assert(!s.join.pmk[i] && !s.anonce[i] && !s.snonce[i]);
    for(unsigned i=0;i<64;++i)assert(!s.ptk[i]);assert(lk_wifi_station_output(&s,ether,sizeof(ether))<0);
}
static void negative(void)
{
    struct lk_wifi_station s;struct model m;start(&s,&m,0);
    lk_wifi_station_tick(&s,1000200);lk_wifi_station_tick(&s,2000200);lk_wifi_station_tick(&s,3000200);
    assert(s.status.phase==LK_WIFI_STA_FAILED && s.status.result==9 && !m.run);
    assert(s.status.failed_phase==LK_WIFI_STA_AUTH && !s.status.failed_command);
    /* Reproduce wifid's asynchronous cleanup before GET_ASSOC_RESULT. Two
     * DISASSOCIATE requests must not erase the pending failure event result. */
    lk_wifi_station_disconnect(&s,0);lk_wifi_station_disconnect(&s,0);
    unsigned char result[8];unsigned result_bytes;
    assert(s.status.phase==LK_WIFI_STA_DOWN && s.status.error==-3 && s.status.result==9);
    assert(!lk_wifi_station_ios_get(&s.status,21,result,sizeof(result),&result_bytes) && u32(result+4)==9);
    assert(!lk_wifi_station_ios_get(&s.status,50,result,sizeof(result),&result_bytes) && u32(result+4)==1);
    assert(m.commands[m.count-3]==LK_WIFI_STA_CH_RELEASE &&
           m.commands[m.count-2]==LK_WIFI_STA_PEER_REMOVE && m.commands[m.count-1]==LK_WIFI_STA_BSS_IDLE);
    assert(m.command[56]==1 && m.command[64]==1 && u16(m.command+78)==254 && m.command[43]==6 && !m.command[83]);
    for(unsigned i=66;i<72;++i)assert(!m.command[i]); /* No stale AP BSSID. */
    /* Retry on the same owner after failure, including open-hotspot flow. */
    const struct lk_wifi_station_io retry={&m,cmd,tx,random_bytes,status,input};
    struct lk_wifi_bss retry_ap=ap(0);struct lk_wifi_join retry_join=join(0);
    assert(!lk_wifi_station_begin(&s,&retry,mac,&retry_join,&retry_ap,4000200));
    assert(s.status.phase==LK_WIFI_STA_CONFIG && !s.status.failed_phase && !s.status.failed_command);
    associate(&s,&m,0);unsigned used;unsigned char o[64];assert(!lk_wifi_station_ios_get(&s.status,13,o,8,&used) && o[4]==4);
    assert(!lk_wifi_station_ios_get(&s.status,9,o,10,&used) && !memcmp(o+4,apmac,6));
    assert(lk_wifi_station_ios_get(&s.status,9,o,9,&used)==22);
    struct lk_wifi_bss b=ap(1);struct lk_wifi_join j=join(1);j.rsn[20]=64;
    const struct lk_wifi_station_io io={&m,cmd,tx,random_bytes,status,input};
    assert(lk_wifi_station_begin(&s,&io,mac,&j,&b,0)<0); /* Require-PMF rejected before TX. */
    unsigned char packet[4096]={0};struct lk_wifi_rx_packet r;
    for(unsigned n=0;n<4096;++n){put(packet,n|(2U<<27));put(packet+4,31U<<16);
        (void)lk_wifi_station_rx_packet(packet,n,&r);}
    /* A CMD_RESULT for another sequence cannot progress the state. */
    start(&s,&m,1);unsigned char wrong[20]={20,0,0,0x38,1,0,2};wrong[12]=3;wrong[5]=s.sequence-1;
    unsigned before=m.count;assert(lk_wifi_station_event(&s,wrong,20,100)==1 && m.count==before);
}
static void management_tx(void)
{
    unsigned char frame[30]={0xb0},packet[80];unsigned used;
    for(unsigned sn=0;sn<4096;++sn){
        frame[22]=(unsigned char)(sn<<4);frame[23]=(unsigned char)(sn>>4);
        assert(!lk_wifi_station_tx_packet(frame,sizeof(frame),1,0,packet,sizeof(packet),&used));
        /* Independent shipping TXD fields: command-format, MCU Q0, normal
         * 802.11/24-byte header, fixed1Mbps, RTS, TXS-to-MCU and legal PID. */
        assert(used==62 && (u32(packet)&65535)==62 && (u32(packet)>>23&3)==2 && !(u32(packet)>>25));
        assert((u32(packet+4)&4095)==2 && (u32(packet+4)>>14&3)==2 && (u32(packet+4)>>16&31)==12);
        assert((u32(packet+8)&15)==11 && (u32(packet+8)&(1U<<9)));
        assert(u32(packet+20)==((32+sn%96)|(1U<<9)) && (u32(packet+24)&8));
        assert(!memcmp(packet+32,frame,sizeof(frame)));
    }
    struct lk_wifi_station s;struct model m;start(&s,&m,0);
    unsigned char done[48]={48,0,0,0x38,0x2d,0,6};done[18]=32;done[20]=s.status.tx_pid;done[24]=2;
    done[25]=3;done[26]=7;
    ++done[20];assert(lk_wifi_station_event(&s,done,sizeof(done),300)==1 && !s.status.tx_done);--done[20];
    done[24]=0;assert(lk_wifi_station_event(&s,done,sizeof(done),300)==1 && !s.status.tx_done);done[24]=2;
    done[18]=33;assert(lk_wifi_station_event(&s,done,sizeof(done),300)<0 && !s.status.tx_done);done[18]=32;
    assert(!lk_wifi_station_event(&s,done,sizeof(done),300));
    assert(s.status.tx_done==1 && !s.status.tx_status && s.status.tx_retries==3 && s.status.tx_rate==7);
    assert(s.status.phase==LK_WIFI_STA_AUTH && !m.run); /* Air ACK is not AP auth. */
    done[21]=3;assert(!lk_wifi_station_event(&s,done,sizeof(done),400));
    assert(s.status.tx_done==2 && s.status.tx_status==3 && s.status.phase==LK_WIFI_STA_AUTH);
    reply(&s,0xb0);ack(&s);assert(s.status.phase==LK_WIFI_STA_ASSOC && s.status.tx_pid!=done[20]);
    assert(lk_wifi_station_event(&s,done,sizeof(done),500)==1 && s.status.tx_done==2);
    puts("WiFi management: MCU Q0/TXS ABI, stale/malformed TX_DONE and failure-result lifetime PASS (no radio)");
}
static void management_rx(void)
{
    /* A complete auth response with every optional RX status group plus a
     * two-byte header offset. Firmware's raw management CLM/LLC status must
     * not hide this valid response; actual integrity failures still drop it. */
    unsigned char packet[256]={0};unsigned offset=32+16+16+16+16+96+2,bytes=offset+30;
    unsigned char *f=packet+offset;f[0]=0xb0;f[26]=2;
    memcpy(f+4,mac,6);memcpy(f+10,apmac,6);memcpy(f+16,apmac,6);
    struct lk_wifi_station s;struct model m;struct lk_wifi_rx_packet r;
    for(unsigned sw=0;sw<2;++sw)for(unsigned flags=0;flags<4;++flags){
        put(packet,bytes|(sw ? 0x38010000U:2U<<27));
        put(packet+4,2|(31U<<16)|(flags&1 ? 1U<<24:0));
        put(packet+8,(1U<<13)|(3U<<29)|(flags&2 ? 1U<<25:0));put(packet+12,6U<<8);
        assert(!lk_wifi_station_rx_packet(packet,bytes,&r) && r.data==f && r.bytes==30 && !r.ethernet);
        start(&s,&m,0);assert(!lk_wifi_station_receive(&s,packet,bytes,300));
        assert(s.pending==LK_WIFI_STA_PEER_AUTH+1 && s.status.rx_auth==1 && !s.status.rejected);
        assert(s.status.rx_management_status==!!flags && !m.run);
        ack(&s);assert(s.status.phase==LK_WIFI_STA_ASSOC);
    }
    const unsigned bad[][3]={{1U<<25,0,0},{1U<<26,0,0},{0,1U<<23,0},
        {0,1U<<24,0},{0,1U<<27,0},{0,0,1U<<24}};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);++i){
        put(packet+4,2|(31U<<16)|bad[i][0]);put(packet+8,(1U<<13)|(3U<<29)|bad[i][1]);put(packet+12,bad[i][2]);
        start(&s,&m,0);assert(lk_wifi_station_receive(&s,packet,bytes,300)==-4);
        assert(s.status.phase==LK_WIFI_STA_AUTH && s.status.rejected==1 && s.status.rx_reject_code==2);
        assert(s.status.rx_reject_rxd[1]==u32(packet+4) && s.status.rx_reject_rxd[2]==u32(packet+8));
    }
    put(packet+12,0);put(packet+4,2|(31U<<16)|(1U<<24));put(packet+8,(1U<<13)|(3U<<29)|(1U<<25));
    /* Never extend this exception to translated data, encrypted management,
     * nonzero version/DS bits, or a fragment, including a forged auth body. */
    for(unsigned mode=0;mode<5;++mode){
        unsigned d2=(1U<<13)|(3U<<29)|(1U<<25);
        f[0]=0xb0;f[1]=0;f[22]=0;
        if(mode==0)d2|=128;if(mode==1)f[1]=0x40;if(mode==2)d2|=4U<<16;
        if(mode==3)f[0]|=1;if(mode==4)f[22]=1;put(packet+8,d2);
        assert(lk_wifi_station_rx_packet(packet,bytes,&r)==-3);
    }
    f[0]=0xb0;f[1]=0;f[22]=0;put(packet+8,1U<<13);
    for(unsigned size=0;size<offset+24;++size)assert(lk_wifi_station_rx_packet(packet,size,&r)<0);
    puts("WiFi raw management RX: full RX groups/offset, CLM/LLC auth progress and integrity/data isolation PASS (no radio)");
}
static void wlan_slots(void)
{
    struct lk_wifi_station s;struct model m;start(&s,&m,0);
    unsigned char packet[512],frame[60]={0},wire[256];unsigned used;
    const unsigned peer_commands[]={LK_WIFI_STA_PEER,LK_WIFI_STA_PEER_AUTH,LK_WIFI_STA_PEER_ASSOC,
        LK_WIFI_STA_PEER_REMOVE,LK_WIFI_STA_PAIRWISE_KEY,LK_WIFI_STA_GROUP_KEY};
    for(unsigned i=0;i<sizeof(peer_commands)/sizeof(peer_commands[0]);++i){
        unsigned cmd=peer_commands[i];assert(!lk_wifi_station_command_packet(&s,cmd,1,packet,sizeof(packet),&used));
        unsigned index=cmd==LK_WIFI_STA_GROUP_KEY ? 1:2;
        assert(packet[48]==0 && packet[49]==index && !(index%8==0));
        if(cmd==LK_WIFI_STA_PAIRWISE_KEY || cmd==LK_WIFI_STA_GROUP_KEY)assert(packet[74]==index);
    }
    assert(!lk_wifi_station_command_packet(&s,LK_WIFI_STA_CONNECTED,1,packet,sizeof(packet),&used));
    assert(u16(packet+72)==1 && u16(packet+78)==2); /* BMC and AP, not BSS/OwnMAC IDs. */
    associate(&s,&m,0);memcpy(frame,mac,6);memcpy(frame+6,apmac,6);frame[12]=8;
    unsigned bytes=raw(wire,frame,sizeof(frame),1,0,0);
    put(wire+4,0);assert(lk_wifi_station_receive(&s,wire,bytes,1000)==1 && !m.received);
    put(wire+4,8);assert(lk_wifi_station_receive(&s,wire,bytes,1000)==1 && !m.received);
    put(wire+4,2);assert(!lk_wifi_station_receive(&s,wire,bytes,1000) && m.received==1);
    memset(frame,255,6);bytes=raw(wire,frame,sizeof(frame),1,0,0);put(wire+4,1);
    assert(!lk_wifi_station_receive(&s,wire,bytes,1000) && m.received==2);
    start(&s,&m,0);memset(frame,0,30);frame[0]=0xb0;
    bytes=raw(wire,frame,30,0,0,0);assert(lk_wifi_station_receive(&s,wire,bytes,1000)==1);
    assert(s.status.rx_packets==1 && s.status.rx_auth==1 && s.status.rx_address_mismatch==1);
    puts("WiFi WTBL: AP2/BMC1 in BSS/STAREC/keys/TXD/RX; search-failure indices0/8 refused PASS (no radio)");
}
static void lifecycle(void)
{
    struct lk_wifi_station s;struct model m;unsigned char wire[64];unsigned used=999;
    associate(&s,&m,0);
    for(unsigned cap=0;cap<32;++cap){memset(wire,0xa5,sizeof(wire));
        assert(lk_wifi_station_link_event(&s.status,wire,cap,&used)==22 && wire[0]==0xa5 && used==999);}
    assert(!lk_wifi_station_link_event(&s.status,wire,32,&used) && used==32 && !wire[0]);
    assert(u32(wire+4)==(unsigned)-42 && !u32(wire+16) && !u32(wire+20) && !u32(wire+24) && !u32(wire+28));
    unsigned commands=m.count,sent=m.tx;
    lk_wifi_station_disconnect(&s,0);
    assert(s.status.phase==LK_WIFI_STA_DISCONNECTING && m.count==commands && m.tx==sent+1);
    assert(m.management && !m.protect && m.bytes==26 && m.frame[0]==0xc0 && u16(m.frame+24)==3);
    assert(!memcmp(m.frame+4,apmac,6) && !memcmp(m.frame+10,mac,6) && !memcmp(m.frame+16,apmac,6));
    lk_wifi_station_disconnect(&s,0);assert(m.tx==sent+1); /* One departure per request. */
    struct lk_wifi_join j=join(0);struct lk_wifi_bss b=ap(0);struct lk_wifi_station_io io={&m,cmd,tx,random_bytes,status,input};
    assert(lk_wifi_station_begin(&s,&io,mac,&j,&b,1000)==-16);
    assert(!lk_wifi_station_ios_get(&s.status,13,wire,8,&used) && !u32(wire+4));
    assert(!lk_wifi_station_ios_get(&s.status,156,wire,32,&used) && used==32 && wire[0]==1 && wire[16]==1 && u32(wire+20)==2);
    unsigned char done[48]={48,0,0,0x38,0x2d,0,6};done[18]=32;done[20]=s.status.tx_pid;done[24]=2;
    ++done[20];assert(lk_wifi_station_event(&s,done,sizeof(done),500)==1 && m.count==commands);--done[20];
    assert(!lk_wifi_station_event(&s,done,sizeof(done),600));
    assert(s.status.phase==LK_WIFI_STA_DOWN && !s.status.result && !s.status.error && m.count==commands+3);
    assert(m.commands[commands]==LK_WIFI_STA_CH_RELEASE && m.commands[commands+1]==LK_WIFI_STA_PEER_REMOVE && m.commands[commands+2]==LK_WIFI_STA_BSS_IDLE);
    associate(&s,&m,0);commands=m.count;lk_wifi_station_disconnect(&s,0);lk_u64 end=s.deadline;
    lk_wifi_station_tick(&s,end-1);assert(s.status.phase==LK_WIFI_STA_DISCONNECTING && m.count==commands);
    lk_wifi_station_tick(&s,end);assert(s.status.phase==LK_WIFI_STA_DOWN && m.count==commands+3);
    associate(&s,&m,0);sent=m.tx;lk_wifi_station_disconnect(&s,-3);
    assert(s.status.phase==LK_WIFI_STA_FAILED && m.tx==sent && !s.status.voluntary);
    puts("WiFi lifecycle: iOS32-byte link data, departure before peer deletion, TX_DONE/stale/timeout, rejoin exclusion PASS (no radio)");
}
static void queries(void)
{
    struct lk_wifi_ios_state state={.enabled=1,.station=1,.country={'C','N'}};
    struct lk_wifi_station_status station={0};unsigned char output[141],reference[140];unsigned used;
    const unsigned types[]={12,15,19,27,51},sizes[]={13,8,24,140,8};
    /* Exercise the exact production dispatcher, not just the isolated
     * base getter. GET12 previously leaked ENOTSUP45 before base discovery. */
    for(unsigned phase=0;phase<=LK_WIFI_STA_FAILED;++phase){
        station.phase=phase;
        for(unsigned i=0;i<5;++i){
            unsigned expected=0;assert(!lk_wifi_ios_get(&state,types[i],reference,sizeof(reference),&expected));
            assert(expected==sizes[i]);
            for(unsigned capacity=0;capacity<=sizes[i];++capacity){
                memset(output,0xa5,sizeof(output));used=999;
                int e=lk_wifi_ios_query(&state,&station,types[i],output,capacity,&used);
                if(capacity<sizes[i])assert(e==22 && used==999 && output[0]==0xa5);
                else assert(!e && used==sizes[i] && !memcmp(output,reference,used) && output[used]==0xa5);
            }
        }
        assert(!lk_wifi_ios_query(&state,&station,12,output,13,&used) && output[4]==8 && output[5]==64);
        assert(!lk_wifi_ios_query(&state,&station,13,output,8,&used));
        assert(output[4]==(phase==LK_WIFI_STA_RUN ? 4:phase==LK_WIFI_STA_AUTH ? 2:
            phase>=LK_WIFI_STA_ASSOC && phase<=LK_WIFI_STA_INSTALL ? 3:0));
    }
    station.phase=LK_WIFI_STA_DOWN;
    assert(lk_wifi_ios_query(&state,&station,9,output,sizeof(output),&used)==6);
    assert(lk_wifi_ios_query(&state,&station,999,output,sizeof(output),&used)==45);
    puts("WiFi query routing: GET12/15/19/27/51 and station queries all phases/bounds PASS");
}
int main(void){crypto();ios();wpa();negative();queries();channel();calibration();activation();management_tx();management_rx();wlan_slots();lifecycle();puts("WiFi station: iOS ABI, open/WPA2 association, MIC/replay, key ACK gating, CNM ACK/grant order, calibration/domain/filter/BSS ABI, RX/TX and timeout PASS (no radio)");}
