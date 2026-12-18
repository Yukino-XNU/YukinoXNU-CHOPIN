/* WPA2-PSK/CCMP and open 2.4GHz legacy station. One worker owns this state;
 * neither MCU submission nor an iOS request can manufacture a connected link. */
#include <lk/wifi_station.h>
#include <string.h>
static unsigned le16(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
static unsigned be16(const unsigned char *p){return (unsigned)p[0]<<8|p[1];}
static void p16(unsigned char *p,unsigned x){p[0]=(unsigned char)x;p[1]=(unsigned char)(x>>8);}
static void b16(unsigned char *p,unsigned x){p[0]=(unsigned char)(x>>8);p[1]=(unsigned char)x;}
static int equal(const unsigned char *a,const unsigned char *b,unsigned n)
{unsigned bad=0;for(unsigned i=0;i<n;++i)bad|=a[i]^b[i];return !bad;}
static int suite(const unsigned char *p,unsigned type)
{return p[0]==0 && p[1]==15 && p[2]==172 && p[3]==type;}
static int rsn(const unsigned char *p,unsigned n,int selected)
{
    if(n<20 || p[0]!=48 || p[1]+2U!=n || le16(p+2)!=1 || !suite(p+4,4))return -1;
    unsigned at=8,count=le16(p+at),found=0;at+=2;
    if(!count || count>(n-at)/4 || (selected && count!=1))return -1;
    for(unsigned i=0;i<count;++i,at+=4)found|=suite(p+at,4);if(!found)return -1;
    if(n-at<2)return -1;count=le16(p+at);at+=2;found=0;
    if(!count || count>(n-at)/4 || (selected && count!=1))return -1;
    for(unsigned i=0;i<count;++i,at+=4)found|=suite(p+at,2);if(!found)return -1;
    if(at==n)return 0;
    if(n-at<2 || (le16(p+at)&(1U<<6)))return -1; /* PMF required is unsupported. */
    at+=2;if(at==n)return 0;
    if(n-at<2)return -1;count=le16(p+at);at+=2;
    if(count>(n-at)/16 || (selected && count))return -1;
    at+=count*16;return at==n || n-at==4 ? 0:-1;
}
static void notify(struct lk_wifi_station *s){if(s->io.status)s->io.status(s->io.context,&s->status);}
static void header(struct lk_wifi_station *,unsigned char *,unsigned);
static int transmit(struct lk_wifi_station *,const void *,unsigned,int,int,int);
static void secrets(struct lk_wifi_station *s)
{
    lk_wifi_secret_clear(s->join.pmk,32);lk_wifi_secret_clear(s->snonce,32);lk_wifi_secret_clear(s->anonce,32);
    lk_wifi_secret_clear(s->ptk,64);lk_wifi_secret_clear(s->gtk,16);lk_wifi_secret_clear(s->saved,sizeof(s->saved));
    s->saved_bytes=0;s->keys_installed=0;s->handshake=0;
}
static void disconnect_finish(struct lk_wifi_station *s,int error)
{
    if(!s || !s->io.command)return;
    int retain=s->status.result>1 && (s->status.phase==LK_WIFI_STA_FAILED || s->status.phase==LK_WIFI_STA_DOWN);
    if(error){s->status.failed_phase=s->status.phase;s->status.failed_command=s->pending;}
    if(s->status.phase!=LK_WIFI_STA_DOWN && s->status.phase!=LK_WIFI_STA_FAILED){
        /* Fire-and-forget cleanup never waits inside BSD callbacks. The worker
         * retains DMA ownership; no radio reset or unrelated service teardown. */
        s->io.command(s->io.context,s,LK_WIFI_STA_CH_RELEASE,++s->sequence&255);
        s->io.command(s->io.context,s,LK_WIFI_STA_PEER_REMOVE,++s->sequence&255);
        s->io.command(s->io.context,s,LK_WIFI_STA_BSS_IDLE,++s->sequence&255);
    }
    s->pending=0;s->deadline=0;s->status.phase=error ? LK_WIFI_STA_FAILED:LK_WIFI_STA_DOWN;
    /* wifid can DISASSOCIATE before it handles our queued ASSOC_DONE event.
     * Preserve a completed failure until the next begin(), so GET21/50 does
     * not turn a timeout back into "result unavailable" and spin forever. */
    if(error || !retain)s->status.error=error;
    if(!error && !retain)s->status.result=0;
    else if(!s->status.result)s->status.result=2;secrets(s);notify(s);
}
void lk_wifi_station_disconnect(struct lk_wifi_station *s,int error)
{
    if(!s || !s->io.command)return;
    if(!error && s->status.phase==LK_WIFI_STA_DISCONNECTING)return;
    if(!error && s->status.phase>=LK_WIFI_STA_ASSOC && s->status.phase<=LK_WIFI_STA_RUN){
        /* Keep the peer/BSS alive until TX_DONE (or a bounded200ms timeout),
         * so deleting WTBL cannot cancel the departure frame in firmware. */
        unsigned char p[26];header(s,p,0xc0);p16(p+24,3); /* DEAUTH_LEAVING */
        s->status.voluntary=1;s->status.phase=LK_WIFI_STA_DISCONNECTING;
        s->pending=0;s->deadline=s->now+200000;notify(s);
        (void)transmit(s,p,sizeof(p),1,0,0);return;
    }
    disconnect_finish(s,error);
}
static int fail(struct lk_wifi_station *s,int error,unsigned result)
{s->status.result=result;lk_wifi_station_disconnect(s,error);return error;}
static int command(struct lk_wifi_station *s,unsigned cmd)
{
    s->pending=cmd+1;s->sequence=(s->sequence+1)&255;s->deadline=s->now+3000000;
    int e=s->io.command(s->io.context,s,cmd,s->sequence);
    if(e)return fail(s,e,2);return 0;
}
static int transmit(struct lk_wifi_station *s,const void *p,unsigned bytes,int management,int protect,int save)
{
    if(management && bytes>=24)s->status.tx_pid=32U+((le16((const unsigned char *)p+22)>>4)%96);
    int e=s->io.transmit(s->io.context,p,bytes,management,protect);
    if(e)return fail(s,e,2);
    ++s->status.tx;
    if(!management)++s->status.data_tx;
    if(save){if(bytes>sizeof(s->saved))return fail(s,-1,2);
        memcpy(s->saved,p,bytes);s->saved_bytes=bytes;s->saved_management=management;s->retries=0;}
    return 0;
}
static void header(struct lk_wifi_station *s,unsigned char *p,unsigned type)
{
    memset(p,0,24);p[0]=(unsigned char)type;memcpy(p+4,s->ap.bssid,6);memcpy(p+10,s->mac,6);memcpy(p+16,s->ap.bssid,6);
    p16(p+22,(s->status.tx&4095)<<4);
}
static int auth(struct lk_wifi_station *s)
{
    unsigned char p[30]={0};header(s,p,0xb0);p16(p+26,1);s->status.phase=LK_WIFI_STA_AUTH;
    s->deadline=s->now+1000000;notify(s);return transmit(s,p,sizeof(p),1,0,1);
}
static int associate(struct lk_wifi_station *s)
{
    unsigned char p[512]={0};header(s,p,0);p16(p+24,1|(s->ap.capability&(0x10|0x20|0x400)));p16(p+26,10);
    unsigned n=28;p[n++]=0;p[n++]=(unsigned char)s->join.ssid_bytes;memcpy(p+n,s->join.ssid,s->join.ssid_bytes);n+=s->join.ssid_bytes;
    for(unsigned at=0;at+2<=s->ap.ie_bytes;){unsigned id=s->ap.ies[at],bytes=s->ap.ies[at+1];
        if(bytes>s->ap.ie_bytes-at-2)return fail(s,-4,14);
        if(id==1 || id==50){if(bytes>16 || n+bytes+2>sizeof(p))return fail(s,-4,11);
            memcpy(p+n,s->ap.ies+at,bytes+2);n+=bytes+2;}
        at+=bytes+2;}
    if(n+s->join.rsn_bytes>sizeof(p))return fail(s,-1,14);
    memcpy(p+n,s->join.rsn,s->join.rsn_bytes);n+=s->join.rsn_bytes;
    s->status.phase=LK_WIFI_STA_ASSOC;s->deadline=s->now+1000000;notify(s);
    return transmit(s,p,n,1,0,1);
}
static int connected(struct lk_wifi_station *s)
{
    if(s->join.auth_upper){s->status.phase=LK_WIFI_STA_KEYS;s->handshake=1;s->deadline=s->now+10000000;notify(s);return 0;}
    return command(s,LK_WIFI_STA_PORT_OPEN);
}
static int run(struct lk_wifi_station *s)
{
    s->pending=0;s->deadline=0;s->status.phase=LK_WIFI_STA_RUN;s->status.result=1;s->status.error=0;
    s->io.command(s->io.context,s,LK_WIFI_STA_CH_RELEASE,++s->sequence&255);
    /* PMK is no longer needed. Retain nonce/KCK to validate an authenticated
     * M3 retransmission without reinstalling the hardware keys. */
    lk_wifi_secret_clear(s->join.pmk,32);notify(s);return 0;
}
int lk_wifi_station_begin(struct lk_wifi_station *s,const struct lk_wifi_station_io *io,const unsigned char *mac,
                          const struct lk_wifi_join *j,const struct lk_wifi_bss *ap,lk_u64 now)
{
    if(!s || !io || !io->command || !io->transmit || !io->random || !mac || !j || !ap)return -1;
    if(s->io.command && s->status.phase==LK_WIFI_STA_DISCONNECTING)return -16;
    if(!j->ssid_bytes || j->ssid_bytes>32 || j->rsn_bytes>LK_WIFI_RSN_MAX || ap->ie_bytes>LK_WIFI_SCAN_IE_MAX ||
       ap->channel<1 || ap->channel>11 || (ap->bssid[0]&1) || ap->ssid_bytes!=j->ssid_bytes ||
       memcmp(ap->ssid,j->ssid,j->ssid_bytes) || !(ap->capability&1))return -4;
    if(j->auth_upper!=0 && j->auth_upper!=8)return -4;
    if(!!(ap->capability&16)!=!!j->auth_upper)return -4;
    if(j->auth_upper){
        if(j->pmk_bytes!=32 || rsn(j->rsn,j->rsn_bytes,1))return -4;
        unsigned found=0;
        for(unsigned at=0;at+2<=ap->ie_bytes;){unsigned n=ap->ies[at+1]+2U;
            if(n>ap->ie_bytes-at)return -4;
            if(ap->ies[at]==48){if(found++ || rsn(ap->ies+at,n,0))return -4;}
            at+=n;}
        if(!found)return -4;
    }
    unsigned token=(s->token+1)&255;
    if(s->io.command){
        if(s->status.phase>=LK_WIFI_STA_ASSOC && s->status.phase<=LK_WIFI_STA_RUN)return -16;
        lk_wifi_station_disconnect(s,0);
    }
    unsigned seq=s->sequence;
    *s=(struct lk_wifi_station){.io=*io,.join=*j,.ap=*ap,.sequence=seq,.token=token,.now=now};
    memcpy(s->mac,mac,6);s->status.phase=LK_WIFI_STA_CONFIG;s->status.channel=ap->channel;s->status.rssi=ap->rssi;
    s->status.ssid_bytes=j->ssid_bytes;memcpy(s->status.ssid,j->ssid,j->ssid_bytes);memcpy(s->status.bssid,ap->bssid,6);
    s->status.auth_upper=j->auth_upper;
    notify(s);return command(s,LK_WIFI_STA_BSS);
}
void lk_wifi_station_tick(struct lk_wifi_station *s,lk_u64 now)
{
    if(!s)return;s->now=now;
    if(!s->deadline || now<s->deadline)return;
    if(s->status.phase==LK_WIFI_STA_DISCONNECTING){disconnect_finish(s,0);return;}
    if(!s->pending && (s->status.phase==LK_WIFI_STA_AUTH || s->status.phase==LK_WIFI_STA_ASSOC) && s->retries<2){
        ++s->retries;s->deadline=now+1000000;
        (void)transmit(s,s->saved,s->saved_bytes,1,0,0);return;
    }
    (void)fail(s,-3,s->status.phase==LK_WIFI_STA_KEYS ? 22:9);
}
int lk_wifi_station_event(struct lk_wifi_station *s,const void *data,unsigned n,lk_u64 now)
{
    if(!s || !data || n<12)return -1;
    const unsigned char *p=data;s->now=now;
    if(le16(p)!=n || (le16(p+2)&0x380f)!=0x3800 || !(p[6]&2))return 1;
    if(p[4]==0x2d && n>=48 && (s->status.phase==LK_WIFI_STA_AUTH || s->status.phase==LK_WIFI_STA_ASSOC || s->status.phase==LK_WIFI_STA_DISCONNECTING)){
        for(unsigned at=16;at+4<=n;){unsigned len=le16(p+at+2);
            if(len<4 || len>n-at)return -4;
            if(!le16(p+at) && len>=32 && p[at+8]==LK_WIFI_WLAN_AP && p[at+4]==s->status.tx_pid){
                ++s->status.tx_done;s->status.tx_status=p[at+5];
                s->status.tx_retries=p[at+9];s->status.tx_rate=le16(p+at+10);notify(s);
                if(s->status.phase==LK_WIFI_STA_DISCONNECTING)disconnect_finish(s,0);
                /* Even SUCCESS only means transmission, not association. */
                return 0;
            }
            at+=len;
        }
        return 1;
    }
    if(p[4]==0x27 && n>=36 && s->status.phase==LK_WIFI_STA_CHANNEL){
        unsigned at=16;
        while(at+4<=n){unsigned len=le16(p+at+2);if(len<4 || len>n-at){s->status.channel_grant=7;return -4;}
            if(!le16(p+at)){
                if(len<20){s->status.channel_grant=7;return -4;}
                if(p[at+4]){s->status.channel_grant=2;at+=len;continue;}
                if(p[at+5]!=s->token){s->status.channel_grant=3;at+=len;continue;}
                s->status.channel_firmware_status=p[at+6];
                if(p[at+6]){s->status.channel_grant=4;return fail(s,-7,9);}
                if(p[at+7]!=s->ap.channel){s->status.channel_grant=5;return fail(s,-4,9);}
                if(p[at+9]!=1){s->status.channel_grant=6;return fail(s,-4,9);}
                s->status.channel_grant=1;
                s->pending=0;return auth(s);}
            at+=len;}
        return 1;
    }
    if(p[4]!=1 || n!=20 || !s->pending || p[5]!=(s->sequence&255) || (p[6]&4))return 1;
    unsigned cmd=s->pending-1,cid=(cmd==LK_WIFI_STA_BSS || cmd==LK_WIFI_STA_CONNECTED || cmd==LK_WIFI_STA_PORT_OPEN) ? 2:3;
    if(cmd==LK_WIFI_STA_CH_REQUEST)cid=0x27;
    if(le16(p+12)!=cid)return 1;
    if(cmd==LK_WIFI_STA_CH_REQUEST){
        unsigned code=p[16]|(unsigned)p[17]<<8|(unsigned)p[18]<<16|(unsigned)p[19]<<24;
        s->status.channel_ack=code ? 2:1;s->status.channel_firmware_status=code;
        if(code)return fail(s,-7,9);
        /* An accepted command is not a channel grant. Keep pending/deadline;
         * only the token/channel/band-validated CNM event may send auth. */
        return 0;
    }
    if(p[16]|p[17]|p[18]|p[19])return fail(s,-7,2);
    s->pending=0;
    switch(cmd){
    case LK_WIFI_STA_BSS:return command(s,LK_WIFI_STA_PEER);
    case LK_WIFI_STA_PEER:s->status.phase=LK_WIFI_STA_CHANNEL;notify(s);return command(s,LK_WIFI_STA_CH_REQUEST);
    case LK_WIFI_STA_PEER_AUTH:return associate(s);
    case LK_WIFI_STA_PEER_ASSOC:return command(s,LK_WIFI_STA_CONNECTED);
    case LK_WIFI_STA_CONNECTED:return connected(s);
    case LK_WIFI_STA_PAIRWISE_KEY:return command(s,LK_WIFI_STA_GROUP_KEY);
    case LK_WIFI_STA_GROUP_KEY:return command(s,LK_WIFI_STA_PORT_OPEN);
    case LK_WIFI_STA_PORT_OPEN:
        if(s->join.auth_upper){s->keys_installed=1;
            if(transmit(s,s->saved,s->saved_bytes,0,0,0))return s->status.error;}
        return run(s);
    default:return 1;
    }
}
static int key_reply(struct lk_wifi_station *s,unsigned info,const unsigned char *replay,const unsigned char *nonce,
                     const void *data,unsigned n)
{
    unsigned char frame[512]={0};unsigned bytes=14+99+n;if(bytes>sizeof(frame))return fail(s,-4,14);
    memcpy(frame,s->ap.bssid,6);memcpy(frame+6,s->mac,6);b16(frame+12,0x888e);
    unsigned char *p=frame+14;p[0]=2;p[1]=3;b16(p+2,95+n);p[4]=2;b16(p+5,info);b16(p+7,16);
    memcpy(p+9,replay,8);if(nonce)memcpy(p+17,nonce,32);b16(p+97,n);if(n)memcpy(p+99,data,n);
    unsigned char digest[20];lk_wifi_wpa_hmac(s->ptk,16,p,99+n,digest);memcpy(p+81,digest,16);
    int e=transmit(s,frame,bytes,0,0,1);lk_wifi_secret_clear(frame,sizeof(frame));lk_wifi_secret_clear(digest,sizeof(digest));return e;
}
static int eapol(struct lk_wifi_station *s,const unsigned char *p,unsigned n)
{
    if(!s->join.auth_upper || n<99 || n>611 || p[1]!=3 || (p[0]!=1 && p[0]!=2) || p[4]!=2 ||
       be16(p+2)!=n-4 || be16(p+97)!=n-99 || be16(p+7)!=16)return -4;
    unsigned info=be16(p+5);
    if(info==0x008a && (s->status.phase==LK_WIFI_STA_KEYS)){
        if(s->handshake==2 && equal(s->anonce,p+17,32) && equal(s->replay,p+9,8))
            return transmit(s,s->saved,s->saved_bytes,0,0,0);
        if(s->handshake!=1 || be16(p+97))return -4;
        if(s->io.random(s->io.context,s->snonce,32))return fail(s,-8,2);
        memcpy(s->anonce,p+17,32);memcpy(s->replay,p+9,8);
        lk_wifi_wpa_ptk(s->join.pmk,s->mac,s->ap.bssid,s->anonce,s->snonce,s->ptk);
        s->handshake=2;s->deadline=s->now+10000000;
        return key_reply(s,0x010a,p+9,s->snonce,s->join.rsn,s->join.rsn_bytes);
    }
    if(info!=0x13ca || s->handshake<2 || !equal(s->anonce,p+17,32))return -4;
    unsigned char copy[611],digest[20];memcpy(copy,p,n);memset(copy+81,0,16);
    lk_wifi_wpa_hmac(s->ptk,16,copy,n,digest);int valid=equal(p+81,digest,16);
    lk_wifi_secret_clear(copy,sizeof(copy));lk_wifi_secret_clear(digest,sizeof(digest));if(!valid)return -4;
    if(s->handshake==3 && equal(p+9,s->last_m3,8)){
        /* KRACK: an authenticated M3 retransmission never reinstalls keys or
         * resets packet numbers. M4 is retained exactly as acknowledged. */
        if(s->keys_installed)return transmit(s,s->saved,s->saved_bytes,0,0,0);
        return 0;
    }
    if(s->handshake!=2 || memcmp(p+9,s->replay,8)<=0 || s->status.phase!=LK_WIFI_STA_KEYS)return -4;
    unsigned char plain[512];unsigned count=sizeof(plain);
    if(lk_wifi_wpa_unwrap(s->ptk+16,p+99,n-99,plain,&count))return -4;
    unsigned gtk=0,rsnie=0;
    for(unsigned at=0;at+2<=count;){unsigned id=plain[at],len=plain[at+1]+2U;
        if(id==0xdd && len==2)break; /* RFC padding: dd 00, followed by zeroes. */
        if(len>count-at){gtk=0;break;}
        if(id==48){if(rsn(plain+at,len,0)){gtk=0;break;}++rsnie;
            /* The AP's M3 must contain its advertised RSN, preventing a
             * valid-MIC handshake from silently changing the selected BSS. */
            int found=0;for(unsigned a=0;a+2<=s->ap.ie_bytes;){unsigned z=s->ap.ies[a+1]+2U;
                if(z>s->ap.ie_bytes-a)break;
                if(s->ap.ies[a]==48 && z==len && equal(plain+at,s->ap.ies+a,z))found=1;a+=z;}
            if(!found){gtk=0;break;}
        }
        if(id==221 && len>=8 && suite(plain+at+2,1)){
            if(len!=24 || gtk++){gtk=0;break;}s->gtk_index=plain[at+6]&3;memcpy(s->gtk,plain+at+8,16);
        }
        at+=len;
    }
    lk_wifi_secret_clear(plain,sizeof(plain));if(gtk!=1 || rsnie!=1)return -4;
    memcpy(s->rsc,p+65,8);memcpy(s->last_m3,p+9,8);s->handshake=3;
    /* Build but do not send M4 until both hardware key installations ACK. */
    unsigned char *m=s->saved;memset(m,0,113);memcpy(m,s->ap.bssid,6);memcpy(m+6,s->mac,6);b16(m+12,0x888e);
    m+=14;m[0]=2;m[1]=3;b16(m+2,95);m[4]=2;b16(m+5,0x030a);b16(m+7,16);memcpy(m+9,p+9,8);
    lk_wifi_wpa_hmac(s->ptk,16,m,99,digest);memcpy(m+81,digest,16);lk_wifi_secret_clear(digest,sizeof(digest));s->saved_bytes=113;
    s->status.phase=LK_WIFI_STA_INSTALL;notify(s);return command(s,LK_WIFI_STA_PAIRWISE_KEY);
}
int lk_wifi_station_receive(struct lk_wifi_station *s,const void *data,unsigned bytes,lk_u64 now)
{
    if(!s || !data || s->status.phase<LK_WIFI_STA_AUTH || s->status.phase>=LK_WIFI_STA_FAILED)return 1;
    ++s->status.rx_packets;
    struct lk_wifi_rx_packet r;int error=lk_wifi_station_rx_packet(data,bytes,&r);
    if(error){
        ++s->status.rejected;s->status.rx_reject_code=(unsigned)-error;
        if(bytes>=16){const unsigned char *p=data;
            for(unsigned i=0;i<4;++i)s->status.rx_reject_rxd[i]=le16(p+4*i)|(lk_u32)le16(p+4*i+2)<<16;}
        return -4;
    }
    s->status.rx_management_status+=r.management_status;
    s->now=now;const unsigned char *p=r.data;unsigned n=r.bytes;unsigned char frame[LK_WIFI_STATION_FRAME];
    if(!r.ethernet && (p[0]&12)==0){
        if((le16(p)&0x4703) || (le16(p+22)&15)){++s->status.rejected;return -4;}
        unsigned type=p[0]&0xfc;
        if(type==0xb0)++s->status.rx_auth;
        if(n<24 || memcmp(p+4,s->mac,6) || memcmp(p+10,s->ap.bssid,6) || memcmp(p+16,s->ap.bssid,6)){
            if(type==0xb0)++s->status.rx_address_mismatch;
            return 1;
        }
        if(type==0xb0 && s->status.phase==LK_WIFI_STA_AUTH && !s->pending){
            if(n<30 || le16(p+24)!=0 || le16(p+26)!=2)return -4;
            if(le16(p+28))return fail(s,-7,6);return command(s,LK_WIFI_STA_PEER_AUTH);
        }
        if(type==0x10 && s->status.phase==LK_WIFI_STA_ASSOC && !s->pending){
            if(n<30)return -4;if(le16(p+26))return fail(s,-7,5);
            s->status.aid=le16(p+28)&0x3fff;if(!s->status.aid || s->status.aid>2007)return fail(s,-4,5);
            return command(s,LK_WIFI_STA_PEER_ASSOC);
        }
        if((type==0xc0 || type==0xa0) && n>=26)return fail(s,-7,2);
        return 1;
    }
    if(r.wlan!=LK_WIFI_WLAN_AP && r.wlan!=LK_WIFI_WLAN_BMC)return 1;
    if(!r.ethernet){
        unsigned fc=le16(p),header=24;
        if((fc&0x030c)!=0x0208 || (fc&0x0400) || (le16(p+22)&15) || memcmp(p+10,s->ap.bssid,6))return 1;
        if(fc&128){header+=2;if(n<header || (p[24]&128))return -4;r.tid=p[24]&15;}else r.tid=16;
        if(fc&0x8000)header+=4;
        if(n<header+8 || p[header]!=0xaa || p[header+1]!=0xaa || p[header+2]!=3 || p[header+3] || p[header+4] || p[header+5])return -4;
        unsigned size=n-header-8+14;if(size>sizeof(frame))return -4;
        memcpy(frame,p+4,6);memcpy(frame+6,p+16,6);memcpy(frame+12,p+header+6,2);memcpy(frame+14,p+header+8,size-14);
        p=frame;n=size;
    }
    if(n<14 || n>1514 || (!(p[0]&1) && memcmp(p,s->mac,6)))return 1;
    unsigned ethertype=be16(p+12);
    if(ethertype==0x888e){if(memcmp(p+6,s->ap.bssid,6))return 1;
        int e=eapol(s,p+14,n-14);if(e)++s->status.rejected;return e;}
    if(s->status.phase!=LK_WIFI_STA_RUN || ethertype<1536)return 1;
    if(s->join.auth_upper){
        if(!s->keys_installed || r.cipher!=4 || !r.pn_valid || !r.pn)return -4;
        unsigned group=!!(p[0]&1);if(r.pn<=s->rx_pn[group][r.tid]){++s->status.rejected;return -4;}
        s->rx_pn[group][r.tid]=r.pn;
    }
    ++s->status.rx;if(s->io.ethernet)s->io.ethernet(s->io.context,p,n);return 0;
}
int lk_wifi_station_output(struct lk_wifi_station *s,const void *data,unsigned n)
{
    if(!s || !data || s->status.phase!=LK_WIFI_STA_RUN)return -6;
    const unsigned char *p=data;
    if(n<14 || n>1514 || memcmp(p+6,s->mac,6) || be16(p+12)<1536 || be16(p+12)==0x888e)return -4;
    return transmit(s,p,n,0,s->join.auth_upper!=0,0);
}
