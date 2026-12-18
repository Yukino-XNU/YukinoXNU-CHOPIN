/* Native BSD Apple80211 control interface. Firmware commands are executed
 * exclusively by kernel_wifi's owner, never under a socket/ifnet callback.
 * IO80211Interface is our registry service, not Apple's binary C++ ABI. */
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSString.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <lk/wifi_registry.h>
extern "C" {
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/mbuf.h>
#include <sys/systm.h>
#include <sys/sockio.h>
#include <sys/kern_event.h>
#include <sys/kpi_socket.h>
#include <sys/sys_domain.h>
#include <sys/conf.h>
#include <sys/proc.h>
#include <sys/uio.h>
#include <sys/fcntl.h>
#include <sys/vnode.h>
#include <net/bpf.h>
#include <net/if.h>
#include <net/if_ether.h>
#include <net/if_types.h>
#include <net/if_dl.h>
#include <net/ethernet.h>
#include <net/kpi_interface.h>
#include <netinet/in.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/vm_param.h>
#include <lk/xnu_wifi.h>
#include <lk/wifi_ios.h>
#include <lk/wifi_scan.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
/* Internal DLIL entry used by the source-built kernel. The full dlil.h pulls
 * private classq headers which are intentionally absent from exported KPI. */
int dlil_post_msg(struct ifnet *,u_int32_t,u_int32_t,struct net_event_data *,u_int32_t,boolean_t);
/* Internal character-device entry; used only by the explicit QEMU fixture. */
int bpfopen(dev_t,int,int,struct proc *);
extern const int nchrdev;
int proto_plumb(protocol_family_t,ifnet_t);
struct yukino_rt_info { int found; uint32_t flags; char ifname[16]; uint32_t gw_ip; uint32_t src_ip; int gw_af; };
void yukino_route_probe_v4(uint32_t dst_host_ip, struct yukino_rt_info *out);
int yukino_route_has_default_v6(char *ifname_out, size_t cap);
}
static_assert(sizeof(lk_wifi_ios_request)==40,"iOS16 ioctl size");
static_assert(__builtin_offsetof(lk_wifi_ios_request,data)==32,"iOS16 user pointer");
OSDefineMetaClassAndStructors(IONetworkInterface,IOService);
OSDefineMetaClassAndStructors(IO80211Interface,IONetworkInterface);
OSDefineMetaClassAndStructors(IO80211Controller,IOService);
/* One physical adapter. Keep callback storage and its lock valid even after
 * asynchronous ifnet_detach; no callback retains the worker's stack probe. */
static struct {
    IOLock *lock;
    ifnet_t interface;
    IO80211Interface *service;
    lk_wifi_ios_state state;
    bool alive,pending,inflight;
    unsigned requested,generation,completed;
    int error;
    unsigned char mac[6];
    char name[16];
    unsigned logged[2][8];
    bool scan_pending,scan_busy,scan_cache_reply;
    unsigned last_hw_scan_ms;
    unsigned scan_count,scan_cursor,scan_generation,ssid_bytes;
    unsigned char ssid[32],bssid[6],channels[32];
    lk_wifi_bss bss[LK_WIFI_SCAN_MAX];
    unsigned cache_count,cache_seen_ms[LK_WIFI_SCAN_MAX];
    unsigned scan_requested_channels;
    lk_wifi_bss cache[LK_WIFI_SCAN_MAX];
    lk_wifi_network_status status;
    lk_wifi_station_status station;
    bool join_pending,disconnect_pending;
    lk_wifi_join join;lk_wifi_bss join_ap;
    unsigned tx_head,tx_tail,tx_count;
    unsigned output_logs,input_logs,media_logs;
    unsigned tx_v4,rx_v4,tx_v6,rx_v6,arp_tx,arp_rx,syn_tx,synack_rx,ack_tx,rst_rx,fin_rx;
    unsigned bad_ip_tx,bad_l4_tx,bad_ip_rx,bad_l4_rx,big_tx,big_rx,frag_tx,frag_rx,tx_err,rx_drop;
    unsigned trace_logs,tcp_logs,big_logs,tls_logs;
    unsigned gw_ip,dns_ip;
    unsigned run_ms,last_rx_ms,last_tx_ms,last_gw_arp_ms,last_dns_rx_ms,last_synack_ms;
    bool diag_running;
    struct {unsigned size;unsigned char data[LK_WIFI_STATION_FRAME];} tx[64];
} net;
/* Requests include a 5456-byte scan buffer. Keep it off the 16KB kernel
 * stack and free it on every early return, including interrupted power waits. */
struct RequestBuffer {
    void *data;unsigned size;
    RequestBuffer(unsigned n):data(IOMalloc(n)),size(n){}
    ~RequestBuffer(){if(data)IOFree(data,size);}
};
static unsigned get32(const unsigned char *p){return p[0]|(unsigned)p[1]<<8|(unsigned)p[2]<<16|(unsigned)p[3]<<24;}
static bool controller_mac(IOService *controller,const unsigned char *address)
{
    OSData *mac=OSData::withBytes(address,6);if(!mac)return false;
    bool ok=controller->setProperty("IOMACAddress",mac);
    controller->setProperty("IOBuiltin",true);mac->release();return ok;
}
static int post_event(const char *interface_name,unsigned code,const void *payload,unsigned bytes)
{
    struct kev_msg message={};
    /* Original iOS __openEventSocket filter: vendor1/class6/subclass1.
     * __eventRead consumes a 16-byte interface name after the24-byte header. */
    char name[16]={};strlcpy(name,interface_name,sizeof(name));
    message.vendor_code=1;message.kev_class=6;message.kev_subclass=1;message.event_code=code;
    message.dv[0].data_ptr=name;message.dv[0].data_length=sizeof(name);
    if(bytes){message.dv[1].data_ptr=(void *)payload;message.dv[1].data_length=bytes;}
    int e=kev_post_msg(&message);
    if(e)IOLog("YN:ev %u rc=%d\n",code,e);
    return e;
}
static void event(unsigned code,const void *payload=NULL,unsigned bytes=0)
{(void)post_event(net.name,code,payload,bytes);}
extern "C" void yukino_wifi_publish_mac(const unsigned char *mac)
{
    unsigned any=0;if(!mac || (mac[0]&1))return;
    for(unsigned i=0;i<6;++i)any|=mac[i];if(!any)return;
    /* MobileGestalt20H392 probes chosen/mac-address-wifi0, then the
     * wlan DT node's local-mac-address. Publish the actual nvdata identity. */
    OSData *value=OSData::withBytes(mac,6);if(!value)return;
    const char *paths[]={"/chosen","/wlan"};
    const char *keys[]={"mac-address-wifi0","local-mac-address"};
    for(unsigned i=0;i<2;++i){
        IORegistryEntry *entry=IORegistryEntry::fromPath(paths[i],gIODTPlane);
        if(entry){entry->setProperty(keys[i],value);entry->release();}
    }
    value->release();
}
static unsigned be16(const unsigned char *p){return ((unsigned)p[0]<<8)|p[1];}
static unsigned be32(const unsigned char *p){return ((unsigned)p[0]<<24)|((unsigned)p[1]<<16)|((unsigned)p[2]<<8)|p[3];}
static unsigned csum16_fold(unsigned sum){while(sum>>16)sum=(sum&0xffffU)+(sum>>16);return sum&0xffffU;}
static unsigned csum16_add(unsigned sum,const unsigned char *p,unsigned n)
{
    for(unsigned i=0;i+1<n;i+=2)sum+=((unsigned)p[i]<<8)|p[i+1];
    if(n&1)sum+=(unsigned)p[n-1]<<8;
    return sum;
}
static unsigned diag_ms(void){uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time(),&ns);return (unsigned)(ns/1000000ULL);}
static void trace_pkt(const unsigned char *f,unsigned n,bool tx)
{
    if(!f || n<14)return;
    unsigned now=diag_ms();
    if(tx)net.last_tx_ms=now;else net.last_rx_ms=now;
    unsigned et=be16(f+12);char d=tx?'T':'R';
    if(et==0x0806U && n>=42){
        if(tx)++net.arp_tx;else ++net.arp_rx;
        if(!tx && net.gw_ip && be32(f+28)==net.gw_ip)net.last_gw_arp_ms=now;
        if(net.trace_logs<48){++net.trace_logs;
            IOLog("YN:arp %c op=%u %u.%u.%u.%u->%u.%u.%u.%u\n",d,be16(f+20),f[28],f[29],f[30],f[31],f[38],f[39],f[40],f[41]);}
        return;
    }
    if(et==0x86ddU){if(tx)++net.tx_v6;else ++net.rx_v6;
        if(n>512){if(tx)++net.big_tx;else ++net.big_rx;
            if(net.big_logs<8){++net.big_logs;IOLog("YN:big %c et=86dd n=%u\n",d,n);}}
        return;}
    if(et!=0x0800U || n<34)return;
    if(tx)++net.tx_v4;else ++net.rx_v4;
    const unsigned char *ip=f+14;unsigned ihl=(ip[0]&0x0fU)*4U,tot=be16(ip+2);
    if(ihl<20 || 14U+ihl>n || tot<ihl)return;
    if(14U+tot>n)tot=n-14U;
    unsigned ip_ok=(csum16_fold(csum16_add(0,ip,ihl))==0xffffU)?1U:0U;
    if(!ip_ok){if(tx)++net.bad_ip_tx;else ++net.bad_ip_rx;}
    unsigned fg=be16(ip+6)&0x3fffU;if(fg){if(tx)++net.frag_tx;else ++net.frag_rx;}
    unsigned pr=ip[9],l4_len=tot-ihl;const unsigned char *l4=ip+ihl;unsigned l4_ok=1U;
    if(!fg && (pr==6U || pr==17U)){
        if(pr==17U && l4_len>=8 && be16(l4+6)==0U)l4_ok=2U;
        else{unsigned ps=csum16_add(0,ip+12,8)+pr+l4_len;
            l4_ok=(csum16_fold(csum16_add(ps,l4,l4_len))==0xffffU)?1U:0U;
            if(!l4_ok){if(tx)++net.bad_l4_tx;else ++net.bad_l4_rx;}}
    }
    if(n>512 || fg){if(n>512){if(tx)++net.big_tx;else ++net.big_rx;}
        if(net.big_logs<8){++net.big_logs;IOLog("YN:big %c et=0800 n=%u fg=%04x ok=%u/%u\n",d,n,fg,ip_ok,l4_ok);}}
    if(!fg && pr==17U && l4_len>=8){
        unsigned sp=be16(l4),dp=be16(l4+2);
        if(!tx && sp==67U && dp==68U && l4_len>=248 && be32(l4+8+236)==0x63825363U){
            unsigned pos=8+240;
            while(pos<l4_len){
                unsigned opt=l4[pos++];if(opt==0)continue;if(opt==255 || pos>=l4_len)break;
                unsigned ol=l4[pos++];if(pos+ol>l4_len)break;
                if(opt==3 && ol>=4)net.gw_ip=be32(l4+pos);
                else if(opt==6 && ol>=4)net.dns_ip=be32(l4+pos);
                pos+=ol;
            }
        }
        if((sp==53U || dp==53U) && l4_len>=20){
            const unsigned char *dn=l4+8;
            if(!tx && ((dn[2]>>7)&1U))net.last_dns_rx_ms=now;
            if(net.trace_logs<48){++net.trace_logs;
                IOLog("YN:dns %c id=%04x qr=%u rc=%u an=%u n=%u ok=%u/%u\n",
                    d,be16(dn),(dn[2]>>7)&1U,dn[3]&0xfU,be16(dn+6),l4_len-8,ip_ok,l4_ok);}
        }
    } else if(!fg && pr==6U && l4_len>=20){
        unsigned sp=be16(l4),dp=be16(l4+2),fl=l4[13];
        if(tx && (fl&0x12U)==0x02U)++net.syn_tx;
        if(!tx && (fl&0x12U)==0x12U){++net.synack_rx;net.last_synack_ms=now;}
        if(tx && (fl&0x10U))++net.ack_tx;
        if(!tx && (fl&0x04U))++net.rst_rx;
        if(!tx && (fl&0x01U))++net.fin_rx;
        if(((fl&0x07U) || net.tcp_logs<12) && net.trace_logs<48){
            ++net.trace_logs;++net.tcp_logs;
            IOLog("YN:tcp %c %u.%u.%u.%u:%u->%u.%u.%u.%u:%u fl=%02x sq=%u n=%u ok=%u/%u\n",
                d,ip[12],ip[13],ip[14],ip[15],sp,ip[16],ip[17],ip[18],ip[19],dp,fl,be32(l4+4),l4_len,ip_ok,l4_ok);
        }
        if((sp==443U || dp==443U) && net.tls_logs<16){
            unsigned thl=((unsigned)(l4[12]>>4))*4U;
            if(thl>=20U && thl<=l4_len && (l4_len-thl)>=5U){
                const unsigned char *pl=l4+thl;unsigned plen=l4_len-thl;
                unsigned ct=pl[0],ver=be16(pl+1),rlen=be16(pl+3);
                if(ver>=0x0300U && ver<=0x0304U && 5U+rlen<=plen){
                    if(ct==0x15U && rlen==2U && ver<=0x0303U){
                        ++net.tls_logs;IOLog("YN:tls %c alt v=%04x l=%u d=%u\n",d,ver,pl[5],pl[6]);
                    }else if(ct==0x16U && rlen>=4U){
                        ++net.tls_logs;IOLog("YN:tls %c hs=%u v=%04x rl=%u\n",d,pl[5],ver,rlen);
                    }
                }
            }
        }
    }
}
static void net_diag_thread(void *arg,wait_result_t)
{
    (void)arg;
    unsigned t_start=diag_ms();
    /* Passive route/status schedule only (no periodic active UDP/TCP probes). */
    static const unsigned marks[10]={2500U,5000U,10000U,20000U,30000U,40000U,45000U,60000U,90000U,120000U};
    static const unsigned char do_rt[10]={1,1,1,1,1,1,0,1,1,0};
    static const unsigned char do_hb[10]={0,0,1,1,1,1,1,1,1,1};
    unsigned rt_idx=0,hb_idx=0;
    for(unsigned ck=0;ck<10;++ck){
        unsigned el=diag_ms()-t_start;
        if(el<marks[ck])IOSleep(marks[ck]-el);
        unsigned now=diag_ms(),tat=now-t_start;
        ifnet_t ifp=NULL;unsigned gw=0,dns=0,ph=0;
        unsigned ltx=0,lrx=0,larp=0,ldns=0,lsa=0;
        IOLockLock(net.lock);
        if(net.alive && net.interface && !ifnet_reference(net.interface))ifp=net.interface;
        gw=net.gw_ip;dns=net.dns_ip;ph=net.station.phase;
        ltx=net.last_tx_ms;lrx=net.last_rx_ms;larp=net.last_gw_arp_ms;ldns=net.last_dns_rx_ms;lsa=net.last_synack_ms;
        IOLockUnlock(net.lock);
        if(!ifp)break;

        unsigned if_fl=(unsigned)ifnet_flags(ifp);
        if(ck==0){
            clock_sec_t csec=0;clock_usec_t cusec=0;
            clock_get_calendar_microtime(&csec,&cusec);
            unsigned yr=1970U+(unsigned)(csec/31556952ULL);
            unsigned ip4=0,msk=0,v6n=0;
            ifaddr_t *al=NULL;
            if(!ifnet_get_address_list_family(ifp,&al,AF_INET) && al){
                for(unsigned i=0;al[i];++i){
                    struct sockaddr_in sa={},sm={};
                    if(!ifaddr_address(al[i],(struct sockaddr *)&sa,sizeof(sa)) && sa.sin_family==AF_INET){
                        ip4=ntohl(sa.sin_addr.s_addr);
                        if(!ifaddr_netmask(al[i],(struct sockaddr *)&sm,sizeof(sm)))msk=ntohl(sm.sin_addr.s_addr);
                        break;
                    }
                }
                ifnet_free_address_list(al);
            }
            ifaddr_t *al6=NULL;
            if(!ifnet_get_address_list_family(ifp,&al6,AF_INET6) && al6){
                for(unsigned i=0;al6[i];++i)++v6n;
                ifnet_free_address_list(al6);
            }
            IOLog("YN:if %u.%u.%u.%u/%u.%u.%u.%u v6=%u gw=%u.%u.%u.%u dns=%u.%u.%u.%u mtu=%u fl=%x cal=%lld(y%u)\n",
                (ip4>>24)&255,(ip4>>16)&255,(ip4>>8)&255,ip4&255,
                (msk>>24)&255,(msk>>16)&255,(msk>>8)&255,msk&255,v6n,
                (gw>>24)&255,(gw>>16)&255,(gw>>8)&255,gw&255,
                (dns>>24)&255,(dns>>16)&255,(dns>>8)&255,dns&255,
                (unsigned)ifnet_mtu(ifp),if_fl,(long long)csec,yr);
        }
        ifnet_release(ifp);

        if(do_rt[ck]){
            struct yukino_rt_info rdef={},rext={};char v6if[16]={};
            yukino_route_probe_v4(0U,&rdef);
            yukino_route_probe_v4(0x01010101U,&rext);
            int d6=yukino_route_has_default_v6(v6if,sizeof(v6if));
            IOLog("YN:rt#%u m=p t=%u at=%u d4=%d(%s %x %u.%u.%u.%u) d6=%d(%s) t1=%d(%s %u.%u.%u.%u s=%u.%u.%u.%u)\n",
                rt_idx,tat,now,rdef.found,rdef.ifname[0]?rdef.ifname:"-",rdef.flags,
                (rdef.gw_ip>>24)&255,(rdef.gw_ip>>16)&255,(rdef.gw_ip>>8)&255,rdef.gw_ip&255,
                d6,v6if[0]?v6if:"-",rext.found,rext.ifname[0]?rext.ifname:"-",
                (rext.gw_ip>>24)&255,(rext.gw_ip>>16)&255,(rext.gw_ip>>8)&255,rext.gw_ip&255,
                (rext.src_ip>>24)&255,(rext.src_ip>>16)&255,(rext.src_ip>>8)&255,rext.src_ip&255);
            ++rt_idx;
        }
        if(do_hb[ck]){
            IOLog("YN:hb#%u t=%u at=%u ph=%u fl=%x v4=%u/%u arp=%u/%u syn=%u/%u ltx=%u lrx=%u larp=%u ldns=%u lsa=%u\n",
                hb_idx,tat,now,ph,if_fl,net.tx_v4,net.rx_v4,net.arp_tx,net.arp_rx,net.syn_tx,net.synack_rx,
                ltx,lrx,larp,ldns,lsa);
            ++hb_idx;
        }
        if(ck==3 || ck==6 || ck==8 || ck==9){
            IOLog("YN:sum t=%u v4=%u/%u v6=%u/%u arp=%u/%u syn=%u/%u rst=%u bc=%u/%u/%u/%u big=%u/%u er=%u/%u\n",
                tat,net.tx_v4,net.rx_v4,net.tx_v6,net.rx_v6,net.arp_tx,net.arp_rx,
                net.syn_tx,net.synack_rx,net.rst_rx,
                net.bad_ip_tx,net.bad_l4_tx,net.bad_ip_rx,net.bad_l4_rx,
                net.big_tx,net.big_rx,net.tx_err,net.rx_drop);
        }
    }
    IOLockLock(net.lock);net.diag_running=false;IOLockUnlock(net.lock);
    thread_terminate(current_thread());
}
static errno_t output(ifnet_t interface,mbuf_t packet)
{
    if(!net.lock){mbuf_freem(packet);return ENETDOWN;}
    unsigned bytes=(unsigned)mbuf_pkthdr_len(packet);int e=0;
    IOLockLock(net.lock);
    if(!net.alive || net.station.phase!=LK_WIFI_STA_RUN)e=ENETDOWN;
    else if(bytes<14 || bytes>1514)e=EMSGSIZE;
    else if(net.tx_count==64)e=ENOBUFS;
    else {auto &slot=net.tx[net.tx_tail];e=mbuf_copydata(packet,0,bytes,slot.data);
        if(!e){
            if(net.output_logs<12){
                unsigned et=((unsigned)slot.data[12]<<8)|slot.data[13];
                ++net.output_logs;
                IOLog("YN:out %u %04x q=%u\n",bytes,et,net.tx_count+1);
            }
            trace_pkt(slot.data,bytes,true);
            slot.size=bytes;net.tx_tail=(net.tx_tail+1)%64;++net.tx_count;
        }}
    if(e)++net.tx_err;
    IOLockUnlock(net.lock);
    if(!e){
        bpf_tap_out(interface,DLT_EN10MB,packet,NULL,0);
        ifnet_stat_increment_out(interface,1,bytes,0);
    }else{
        ifnet_stat_increment_out(interface,0,0,1);
    }
    mbuf_freem(packet);return e;
}
static void detached(ifnet_t interface){ifnet_release(interface);}
static int result(unsigned type,bool set,int error)
{
    IOLockLock(net.lock);
    if(set)++net.status.sets;else ++net.status.gets;
    net.status.last_type=type;net.status.last_error=error;
    IOLockUnlock(net.lock);return error;
}
static errno_t media(void *data,unsigned size)
{
    lk_u64 address;unsigned count;
    int error=lk_wifi_ios_media(data,size,&address,&count);
    if(!error && count){
        if(address>=MACH_VM_MAX_ADDRESS || count>MACH_VM_MAX_ADDRESS-address)error=EFAULT;
        else {const unsigned word=0x80;error=copyout(&word,(user_addr_t)address,count);}
    }
    if(!error && net.lock){
        IOLockLock(net.lock);bool up=net.station.phase==LK_WIFI_STA_RUN;
        unsigned mlogs=net.media_logs;if(up && mlogs<4)++net.media_logs;
        IOLockUnlock(net.lock);
        /* struct ifmediareq: ifm_mask is at +20, ifm_status is at +24. */
        ((unsigned char *)data)[24]=up ? 3:1;
        if(up && mlogs<4)IOLog("YN:med %u\n",((unsigned char *)data)[24]);
    }
    if(net.lock){IOLockLock(net.lock);++net.status.media;IOLockUnlock(net.lock);}
    return error;
}
static errno_t ioctl(ifnet_t interface,unsigned long cmd,void *data)
{
    if(!data && cmd!=SIOCSIFFLAGS)return EINVAL;
    unsigned media_size=lk_wifi_ios_media_size(cmd);
    if(media_size)return media(data,media_size);
    if(cmd==SIOCSIFFLAGS){
        if(net.lock && !(ifnet_flags(interface)&IFF_UP)){
            IOLockLock(net.lock);net.disconnect_pending=true;net.join_pending=false;
            net.tx_count=0;lk_wifi_secret_clear(&net.join,sizeof(net.join));IOLockUnlock(net.lock);
        }
        return 0;
    }
    if(cmd==SIOCSIFADDR){
        IOLog("YukinoXNU: WiFi en0 SIOCSIFADDR\n");
        bool start_diag=false;
        if(net.lock){IOLockLock(net.lock);if(!net.diag_running){net.diag_running=true;start_diag=true;}IOLockUnlock(net.lock);}
        if(start_diag){thread_t th=NULL;if(kernel_thread_start(net_diag_thread,NULL,&th)==KERN_SUCCESS)thread_deallocate(th);
            else {IOLockLock(net.lock);net.diag_running=false;IOLockUnlock(net.lock);}}
        return ifnet_set_flags(interface,IFF_UP,IFF_UP);
    }
    if(cmd==SIOCADDMULTI || cmd==SIOCDELMULTI)return 0;
    if(cmd==SIOCGIFDEVMTU){
        struct ifreq *ifr=(struct ifreq *)data;
        ifr->ifr_devmtu.ifdm_current=ifnet_mtu(interface);
        ifr->ifr_devmtu.ifdm_max=ETHERMTU;
        ifr->ifr_devmtu.ifdm_min=576;
        return 0;
    }
    if(cmd==SIOCSIFMTU){unsigned mtu=((ifreq *)data)->ifr_mtu;
        return mtu>=576 && mtu<=1500 ? ifnet_set_mtu(interface,mtu):EINVAL;}
    if(cmd!=LK_WIFI_IOS_GET && cmd!=LK_WIFI_IOS_SET)return EOPNOTSUPP;
    lk_wifi_ios_request r;memcpy(&r,data,sizeof(r));
    if(cmd==LK_WIFI_IOS_SET && r.type==22 && !strncmp(r.name,net.name,sizeof(r.name))){
        IOLockLock(net.lock);net.disconnect_pending=true;net.join_pending=false;lk_wifi_secret_clear(&net.join,sizeof(net.join));
        IOLockUnlock(net.lock);return result(r.type,true,0);
    }
    if(cmd==LK_WIFI_IOS_GET && !strncmp(r.name,net.name,sizeof(r.name)) && !r.data && !r.length &&
       (r.type==13 || r.type==15 || r.type==21 || r.type==50)){
        IOLockLock(net.lock);
        if(!net.alive){IOLockUnlock(net.lock);return result(r.type,false,ENXIO);}
        lk_wifi_ios_state state=net.state;
        lk_wifi_station_status station=net.station;
        bool scanning=net.scan_busy;
        unsigned bit=r.type&255;
        bool log=!(net.logged[0][bit/32]&(1U<<(bit%32)));
        if(log)net.logged[0][bit/32]|=1U<<(bit%32);
        IOLockUnlock(net.lock);
        unsigned char scalar[8]={};unsigned used=0;
        int error=lk_wifi_ios_query(&state,&station,r.type,scalar,sizeof(scalar),&used);
        unsigned value=0;
        if(!error && used>=8){
            value=get32(scalar+4);
            if(r.type==13 && !value && scanning)value=1;
            ((lk_wifi_ios_request *)data)->value=value;
        }
        if(log || (r.type==21 && value))IOLog("YN:gs t=%u v=%u rc=%d\n",r.type,value,error);
        return result(r.type,false,error);
    }
    if(strncmp(r.name,net.name,sizeof(r.name)) || !r.data || !r.length || r.length>LK_WIFI_IOS_DATA_MAX ||
       r.data>=MACH_VM_MAX_ADDRESS || r.length>MACH_VM_MAX_ADDRESS-r.data){
        if(cmd==LK_WIFI_IOS_SET)IOLog("YN:set_bad t=%u l=%u v=%u d=%u\n",r.type,r.length,r.value,r.data!=0);
        return result(r.type,cmd==LK_WIFI_IOS_SET,EINVAL);
    }
    RequestBuffer storage(r.length);if(!storage.data)return result(r.type,cmd==LK_WIFI_IOS_SET,ENOMEM);
    unsigned char *buffer=(unsigned char *)storage.data;unsigned used=0;
    IOLockLock(net.lock);
    if(!net.alive){IOLockUnlock(net.lock);return result(r.type,cmd==LK_WIFI_IOS_SET,ENXIO);}
    lk_wifi_ios_state state=net.state;
    unsigned direction=cmd==LK_WIFI_IOS_SET,bit=r.type&255;
    bool log=r.type<256 && !(net.logged[direction][bit/32]&(1U<<(bit%32)));
    if(log)net.logged[direction][bit/32]|=1U<<(bit%32);
    IOLockUnlock(net.lock);
    int error;
    if(cmd==LK_WIFI_IOS_GET){
        if(r.type==11){
            IOLockLock(net.lock);
            unsigned generation=net.scan_generation,cursor=net.scan_cursor;
            /* Original20H392 treats BSD EIO(5) as end-of-list, not ENOENT.
             * Keep actual scan failures distinguishable from that sentinel. */
            error=net.scan_busy ? EBUSY:net.status.scan_error ? ETIMEDOUT:
                net.scan_cursor==net.scan_count ? EIO:
                lk_wifi_scan_ios(&net.bss[net.scan_cursor],buffer,r.length,&used);
            IOLockUnlock(net.lock);
            /* User faults must never hold the lock needed by the MCU owner. */
            if(!error){error=copyout(buffer,(user_addr_t)r.data,used);
                IOLockLock(net.lock);
                if(!error){if(generation==net.scan_generation && cursor==net.scan_cursor)++net.scan_cursor;else error=EBUSY;}
                IOLockUnlock(net.lock);}
            if(!error)((lk_wifi_ios_request *)data)->length=used;
            return result(r.type,false,error);
        }
        if(r.type==103){
            IOLockLock(net.lock);
            bool associated=net.station.phase==LK_WIFI_STA_RUN;
            lk_wifi_bss ap=net.join_ap;
            IOLockUnlock(net.lock);
            error=associated ? lk_wifi_scan_ios(&ap,buffer,r.length,&used):ENXIO;
            if(!error)error=copyout(buffer,(user_addr_t)r.data,used);
            if(!error)((lk_wifi_ios_request *)data)->length=used;
            if(log)IOLog("YN:g103 l=%u u=%u rc=%d\n",r.length,used,error);
            return result(r.type,false,error);
        }
        IOLockLock(net.lock);lk_wifi_station_status station=net.station;IOLockUnlock(net.lock);
        error=lk_wifi_ios_query(&state,&station,r.type,buffer,r.length,&used);
        if(!error)error=copyout(buffer,(user_addr_t)r.data,used);
        if(!error){((lk_wifi_ios_request *)data)->length=used;}
    }else{
        if(r.type==20){
            error=copyin((user_addr_t)r.data,buffer,r.length);lk_wifi_join join={};
            if(!error)error=lk_wifi_ios_join(buffer,r.length,&join);
            if(error && r.length>=80)IOLog("YN:as_f l=%u v=%u m=%u al=%u au=%u rsn=%u kt=%u kl=%u rc=%d\n",
                r.length,get32(buffer),buffer[4]|(buffer[5]<<8),buffer[6]|(buffer[7]<<8),
                buffer[8]|(buffer[9]<<8),r.length>=206?(buffer[204]|(buffer[205]<<8)):0,
                get32(buffer+64),get32(buffer+60),error);
            lk_wifi_secret_clear(buffer,r.length);
            if(!error){
                IOLockLock(net.lock);
                if(!net.alive || !net.state.enabled)error=ENETDOWN;
                else if(net.scan_busy || net.pending || net.inflight || net.join_pending ||
                    (net.station.phase!=LK_WIFI_STA_DOWN && net.station.phase!=LK_WIFI_STA_FAILED && net.station.phase!=LK_WIFI_STA_RUN))error=EBUSY;
                else {
                    unsigned any=0;for(unsigned i=0;i<6;++i)any|=join.bssid[i];
                    const lk_wifi_bss *found=NULL;
                    for(unsigned pass=0;pass<2 && !found;++pass){
                        const lk_wifi_bss *arr=pass ? net.cache:net.bss;
                        unsigned cnt=pass ? net.cache_count:net.scan_count;
                        for(unsigned i=0;i<cnt;++i){const auto &b=arr[i];
                            if(b.ssid_bytes==join.ssid_bytes && !memcmp(b.ssid,join.ssid,join.ssid_bytes) &&
                               (!any || !memcmp(b.bssid,join.bssid,6)) && (!found || b.rssi>found->rssi))found=&b;}
                    }
                    if(!found)error=ENOENT;
                    else {net.join=join;net.join_ap=*found;net.join_pending=true;}
                }
                IOLockUnlock(net.lock);
            }
            IOLog("YN:as s=%u w=%u q=%u rc=%d\n",join.ssid_bytes,join.auth_upper==8,!error,error);
            lk_wifi_secret_clear(&join,sizeof(join));return result(r.type,true,error);
        }
        if(r.type==10){
            error=copyin((user_addr_t)r.data,buffer,r.length);
            if(!error)error=lk_wifi_ios_scan(buffer,r.length);
            if(error)return result(r.type,true,error);
            IOLockLock(net.lock);
            if(!net.alive)error=ENXIO;
            else if(!net.state.enabled)error=ENETDOWN;
            else if(net.scan_busy || net.pending || net.inflight || net.join_pending ||
                (net.station.phase>LK_WIFI_STA_DOWN && net.station.phase<LK_WIFI_STA_RUN))error=EBUSY;
            else {
                unsigned now=diag_ms();
                net.scan_cache_reply=(net.station.phase==LK_WIFI_STA_RUN && net.cache_count>0 &&
                    ((net.run_ms && now-net.run_ms<20000U) ||
                     (net.last_hw_scan_ms && now-net.last_hw_scan_ms<30000U)));
                net.scan_pending=net.scan_busy=true;net.scan_count=net.scan_cursor=0;++net.scan_generation;
                net.ssid_bytes=get32(buffer+16);memcpy(net.ssid,buffer+20,net.ssid_bytes);memcpy(net.bssid,buffer+8,6);
                memset(net.channels,0,sizeof(net.channels));
                unsigned count=get32(buffer+68);
                net.scan_requested_channels=count;
                if(!count)memset(net.channels,255,sizeof(net.channels));
                for(unsigned i=0;i<count;++i){unsigned ch=get32(buffer+76+i*12);net.channels[ch/8]|=1U<<(ch%8);}
                ++net.status.scans;net.status.results=0;net.status.scan_error=0;
            }
            IOLockUnlock(net.lock);
            IOLog("YN:sr l=%u rc=%d\n",r.length,error);
            return result(r.type,true,error);
        }
        if(r.type!=19){if(r.type!=383 && r.type!=51)IOLog("YN:set_unsup t=%u l=%u v=%u\n",r.type,r.length,r.value);return result(r.type,true,EOPNOTSUPP);}
        if(r.length!=24)return result(r.type,true,EINVAL);
        error=copyin((user_addr_t)r.data,buffer,r.length);
        unsigned enabled=0;if(!error)error=lk_wifi_ios_power(buffer,r.length,&enabled);
        if(error)return result(r.type,true,error);
        IOLockLock(net.lock);
        if(!net.alive)error=ENXIO;
        else if(net.pending || net.inflight)error=EBUSY;
        else if(net.state.enabled!=enabled){
            if(!enabled){net.join_pending=false;net.tx_count=0;lk_wifi_secret_clear(&net.join,sizeof(net.join));}
            net.pending=true;net.requested=enabled;unsigned generation=++net.generation;
            uint64_t deadline;clock_interval_to_deadline(4,kSecondScale,&deadline);
            while(net.alive && net.completed!=generation){
                int result=IOLockSleepDeadline(net.lock,&net.completed,deadline,THREAD_INTERRUPTIBLE);
                if(result==THREAD_TIMED_OUT || result==THREAD_INTERRUPTED){error=ETIMEDOUT;break;}
            }
            if(!error)error=net.alive ? net.error:ENXIO;
        }
        IOLockUnlock(net.lock);
    }
    if(log)IOLog("YN:io %s t=%u l=%u rc=%d\n",cmd==LK_WIFI_IOS_GET ? "GET":"SET",r.type,r.length,error);
    return result(r.type,cmd==LK_WIFI_IOS_SET,error);
}
static int allocate(const char *name,unsigned unit,const unsigned char *mac,ifnet_t *interface,ifnet_output_func send=output)
{
    ifnet_init_eparams params={};params.ver=IFNET_INIT_CURRENT_VERSION;params.len=sizeof(params);
    params.flags=IFNET_INIT_LEGACY|IFNET_INIT_NX_NOAUTO;
    params.uniqueid=mac;params.uniqueid_len=6;params.name=name;params.unit=unit;
    params.family=IFNET_FAMILY_ETHERNET;params.type=IFT_ETHER;params.subfamily=IFNET_SUBFAMILY_WIFI;
    params.output=send;params.demux=ether_demux;params.add_proto=ether_add_proto;params.del_proto=ether_del_proto;
    params.check_multi=ether_check_multi;params.framer_extended=ether_frameout_extended;
    static const unsigned char broadcast[6]={255,255,255,255,255,255};
    params.broadcast_addr=broadcast;params.broadcast_len=6;params.ioctl=ioctl;params.detach=detached;
    int error=ifnet_allocate_extended(&params,interface);if(error)return error;
    /* DLIL doesn't infer these from family/type. Without addrlen, attach(NULL)
     * creates a zero-length AF_LINK address and set_lladdr(mac,6) returns EINVAL. */
    if((error=ifnet_set_addrlen(*interface,ETHER_ADDR_LEN)) ||
       (error=ifnet_set_hdrlen(*interface,sizeof(ether_header))) ||
       (error=ifnet_set_mtu(*interface,1500)) ||
       (error=ifnet_set_flags(*interface,IFF_BROADCAST|IFF_SIMPLEX|IFF_MULTICAST,0xffff))){
        ifnet_release(*interface);*interface=NULL;
    }
    return error;
}
static int attach(ifnet_t interface,const unsigned char *mac)
{
    sockaddr_dl address={};address.sdl_len=sizeof(address);address.sdl_family=AF_LINK;
    address.sdl_type=IFT_ETHER;address.sdl_alen=ETHER_ADDR_LEN;
    memcpy(LLADDR(&address),mac,ETHER_ADDR_LEN);
    return ifnet_attach(interface,&address);
}
static int failed(int error){net.status.error=error;return error;}
extern "C" int yukino_wifi_network_start(void *provider,const struct lk_wifi_probe *p)
{
    if(!provider || !p || !p->control_ready || !p->device_active || p->nvram_stage!=5 || p->nvram_error)return EINVAL;
    if(net.lock)return EBUSY;
    net.lock=IOLockAlloc();if(!net.lock)return ENOMEM;
    memcpy(net.mac,p->nvram.mac,6);memcpy(net.state.country,p->nvram.country,2);net.state.enabled=net.state.station=1;
    net.status.stage=1;
    int error=allocate("en",0,net.mac,&net.interface);if(error)return failed(error);
    net.status.stage=2;error=attach(net.interface,net.mac);
    if(error){ifnet_release(net.interface);net.interface=NULL;return error;}
    net.status.stage=3;unsigned char actual[6];
    error=ifnet_lladdr_copy_bytes(net.interface,actual,sizeof(actual));
    if(!error && (memcmp(actual,net.mac,6) || ifnet_addrlen(net.interface)!=6 || ifnet_hdrlen(net.interface)!=14))error=EINVAL;
    if(error){yukino_wifi_network_stop();return failed(error);}
    /* DHCP/ARP open /dev/bpf and BIOCSETIF before an IP address exists.
     * ifnet_attach alone does not register a BPF data-link provider. */
    error=bpf_attach(net.interface,DLT_EN10MB,sizeof(ether_header),NULL,NULL);
    if(error){yukino_wifi_network_stop();return failed(error);}
    snprintf(net.name,sizeof(net.name),"%s%u",ifnet_name(net.interface),ifnet_unit(net.interface));
    net.service=new IO80211Interface;
    if(!net.service || !net.service->init() || !net.service->attach((IOService *)provider)){
        if(net.service){net.service->release();net.service=NULL;}
        yukino_wifi_network_stop();return failed(ENOMEM);
    }
    net.service->setName(net.name);net.service->setProperty("BSD Name",net.name);
    /* __Apple80211FindService builds IOPropertyMatch{IOInterfaceName:name},
     * not a BSD Name match. Missing it prevents binding before GET12. */
    net.service->setProperty("IOInterfaceName",net.name);
    net.service->setProperty("IOInterfaceNamePrefix","en");
    net.service->setProperty("IOInterfaceUnit",ifnet_unit(net.interface),32);
    net.service->setProperty("IOInterfaceType",IFT_ETHER,32);
    net.service->setProperty("IOInterfaceSubType",IFNET_SUBFAMILY_WIFI,32);
    net.service->setProperty("IOInterfaceState",1,32);
    /* Original iOS __isInfraInterface rejects a service without this role,
     * even when its class and BSD name match. */
    net.service->setProperty("IO80211InterfaceRole","Infrastructure");
    net.service->setProperty("IOBuiltin",true);
    net.service->setProperty("IOPrimaryInterface",true);
    net.service->setProperty("IO80211ControlReady",true);
    net.service->setProperty("IO80211AssociationReady",true);
    net.service->setProperty("IO80211PowerState",1,32);
    /* configd reads the controller dictionary, not the child's MAC. */
    if(!controller_mac((IOService *)provider,net.mac)){yukino_wifi_network_stop();return failed(ENOMEM);}
    IOLockLock(net.lock);net.alive=true;net.status.stage=4;IOLockUnlock(net.lock);
    net.service->registerService();
    IOLog("YukinoXNU: IO80211 %s attached\n",net.name);
    return 0;
}
extern "C" int yukino_wifi_network_scan_request(void)
{
    if(!net.lock)return 0;
    IOLockLock(net.lock);int pending=net.alive && net.scan_pending;
    bool cached=pending && net.scan_cache_reply;
    if(pending){net.scan_pending=false;net.scan_cache_reply=false;}
    IOLockUnlock(net.lock);
    if(cached){yukino_wifi_network_scan_complete(0,0xfeU,0U);return 0;}
    return pending;
}
extern "C" void yukino_wifi_network_scan_channels(unsigned char out[32])
{
    if(!out)return;
    if(!net.lock){memset(out,255,32);return;}
    IOLockLock(net.lock);memcpy(out,net.channels,32);IOLockUnlock(net.lock);
}
extern "C" int yukino_wifi_network_join_request(struct lk_wifi_join *j,struct lk_wifi_bss *b)
{
    if(!net.lock || !j || !b)return 0;
    IOLockLock(net.lock);int pending=net.alive && net.join_pending;
    if(pending){*j=net.join;*b=net.join_ap;net.join_pending=false;lk_wifi_secret_clear(&net.join,sizeof(net.join));}
    IOLockUnlock(net.lock);return pending;
}
extern "C" int yukino_wifi_network_disconnect_request(void)
{
    if(!net.lock)return 0;IOLockLock(net.lock);int pending=net.disconnect_pending;
    net.disconnect_pending=false;IOLockUnlock(net.lock);return pending;
}
extern "C" int yukino_wifi_network_transmit(void *p,unsigned capacity,unsigned *bytes)
{
    if(!net.lock || !p || !bytes)return 0;IOLockLock(net.lock);int ready=net.alive && net.tx_count;
    if(ready){auto &slot=net.tx[net.tx_head];if(slot.size>capacity)ready=0;
        else {*bytes=slot.size;memcpy(p,slot.data,slot.size);net.tx_head=(net.tx_head+1)%64;--net.tx_count;}}
    IOLockUnlock(net.lock);return ready;
}
extern "C" void yukino_wifi_network_station(const struct lk_wifi_station_status *s)
{
    if(!net.lock || !s)return;
    IOLockLock(net.lock);unsigned before=net.station.phase;bool up=s->phase==LK_WIFI_STA_RUN;
    net.station=*s;net.status.station_phase=s->phase;
    /* wifid commonly sends DISASSOCIATE after a failed join. Keep the last
     * failure visible until a new association actually starts. */
    if(s->phase==LK_WIFI_STA_FAILED || s->phase==LK_WIFI_STA_CONFIG || s->phase==LK_WIFI_STA_RUN){
        net.status.station_error=s->error;net.status.failed_phase=s->failed_phase;
        net.status.failed_command=s->failed_command;
        net.status.channel_ack=s->channel_ack;net.status.channel_grant=s->channel_grant;
        net.status.channel_firmware_status=s->channel_firmware_status;
    }
    if(s->phase!=LK_WIFI_STA_DOWN){net.status.tx_done=s->tx_done;net.status.tx_status=s->tx_status;
        net.status.rx_auth=s->rx_auth;net.status.rx_rejected=s->rejected;
        net.status.rx_packets=s->rx_packets;net.status.rx_reject_code=s->rx_reject_code;
        net.status.rx_address_mismatch=s->rx_address_mismatch;}
    if(up && before!=LK_WIFI_STA_RUN){net.run_ms=diag_ms();net.last_rx_ms=0;net.last_tx_ms=0;net.last_gw_arp_ms=0;net.last_dns_rx_ms=0;net.last_synack_ms=0;}
    if(!up){net.tx_head=net.tx_tail=net.tx_count=0;net.output_logs=0;net.input_logs=0;net.media_logs=0;net.trace_logs=0;net.tcp_logs=0;net.big_logs=0;net.tls_logs=0;}
    bool alive=net.alive;IOLockUnlock(net.lock);
    IOLog("YN:sta p=%u r=%u rc=%d ch=%u a=%u tx=%u rx=%u rj=%u\n",
        s->phase,s->result,s->error,s->channel,s->aid,s->tx,s->rx,s->rejected);
    if(s->phase==LK_WIFI_STA_FAILED)
        IOLog("YN:jfail p=%u e=%d g=%u rx=%u a=%u m=%u\n",
            s->failed_phase,s->error,s->channel_grant,s->rx_packets,s->rx_auth,s->rx_management_status);
    if(!alive)return;
    if(net.service)net.service->setProperty("IO80211Associated",up);
    if(up || before==LK_WIFI_STA_RUN || s->phase==LK_WIFI_STA_FAILED){
        ifnet_set_flags(net.interface,up ? IFF_RUNNING:0,IFF_RUNNING);
        dlil_post_msg((struct ifnet *)net.interface,KEV_DL_SUBCLASS,up ? KEV_DL_LINK_ON:KEV_DL_LINK_OFF,NULL,0,FALSE);
        unsigned char payload[32];unsigned bytes=0;
        if(!lk_wifi_station_link_event(s,payload,sizeof(payload),&bytes))event(4,payload,bytes);
        event(2);event(3);
        IOLog("YN:lnk u=%u b=%u f=%x\n",up,bytes,ifnet_flags(net.interface));
    }
    if(up || s->phase==LK_WIFI_STA_FAILED){
        /* Original __eventRead accepts an explicit4-byte error (0=success).
         * Failed joins retain the existing GET21 result conversion path. */
        unsigned success=0;if(up)event(9,&success,sizeof(success));else event(9);
        if(up && s->auth_upper)event(20);
    }
    if(up && before!=LK_WIFI_STA_RUN)IOLog("YukinoXNU: WiFi RUN\n");
}
extern "C" void yukino_wifi_network_input(const void *data,unsigned bytes)
{
    if(!net.lock || !data || bytes<14 || bytes>1514)return;
    ifnet_t interface=NULL;bool log_in=false;IOLockLock(net.lock);
    if(net.alive && net.station.phase==LK_WIFI_STA_RUN && !ifnet_reference(net.interface)){
        interface=net.interface;
        if(net.input_logs<12){++net.input_logs;log_in=true;}
    }
    IOLockUnlock(net.lock);if(!interface)return;
    if(log_in){
        const unsigned char *p=(const unsigned char *)data;
        IOLog("YN:in %u %04x\n",bytes,((unsigned)p[12]<<8)|p[13]);
    }
    unsigned int chunks=1;
    mbuf_t m=NULL;
    trace_pkt((const unsigned char *)data,bytes,false);
    if(!mbuf_allocpacket(MBUF_DONTWAIT,bytes,&chunks,&m)){
        if(mbuf_copyback(m,0,bytes,data,MBUF_DONTWAIT)){++net.rx_drop;mbuf_freem(m);}
        else {bpf_tap_in(interface,DLT_EN10MB,m,NULL,0);
            mbuf_pkthdr_setrcvif(m,interface);mbuf_pkthdr_setheader(m,mbuf_data(m));
            mbuf_adj(m,14);struct ifnet_stat_increment_param stats={};stats.packets_in=1;stats.bytes_in=bytes;
            if(ifnet_input(interface,m,&stats))++net.rx_drop;}
    }else{++net.rx_drop;}
    ifnet_release(interface);
}
/* iOS splits scans by band and sometimes by SSID. The firmware listens on
 * all 21 channels each time. Reuse recent observations only within the
 * current request's filters. All three helpers run under net.lock. */
static bool scan_matches(const lk_wifi_bss &b)
{
    if(!b.channel || b.channel>165 || !(net.channels[b.channel/8]&(1U<<(b.channel%8))))return false;
    if(net.ssid_bytes && (b.ssid_bytes!=net.ssid_bytes || memcmp(b.ssid,net.ssid,net.ssid_bytes)))return false;
    bool zero=true,broadcast=true;
    for(unsigned i=0;i<6;++i){
        zero=zero && !net.bssid[i];
        broadcast=broadcast && net.bssid[i]==255;
    }
    return zero || broadcast || !memcmp(b.bssid,net.bssid,6);
}
static void scan_insert(const lk_wifi_bss &b,bool replace)
{
    unsigned at=0;
    while(at<net.scan_count && memcmp(net.bss[at].bssid,b.bssid,6))++at;
    if(at==LK_WIFI_SCAN_MAX || (at<net.scan_count && !replace))return;
    net.bss[at]=b;
    if(at==net.scan_count)++net.scan_count;
}
static void scan_remember(const lk_wifi_bss &b,unsigned now)
{
    unsigned i=0,oldest=0;
    for(;i<net.cache_count;++i){
        if(!memcmp(net.cache[i].bssid,b.bssid,6))break;
        if(now-net.cache_seen_ms[i]>now-net.cache_seen_ms[oldest])oldest=i;
    }
    if(i==LK_WIFI_SCAN_MAX)i=oldest;
    else if(i==net.cache_count)++net.cache_count;
    net.cache[i]=b;
    net.cache_seen_ms[i]=now;
}
extern "C" void yukino_wifi_network_scan_bss(const struct lk_wifi_bss *b)
{
    if(!b || !net.lock || !b->ssid_bytes || b->ssid_bytes>32 || !b->channel || b->channel>165)return;
    IOLockLock(net.lock);
    if(net.alive && net.scan_busy){
        scan_remember(*b,diag_ms());
        if(scan_matches(*b))scan_insert(*b,true);
        net.status.results=net.scan_count;
    }
    IOLockUnlock(net.lock);
}
extern "C" void yukino_wifi_network_scan_complete(int error,unsigned channels,unsigned frames)
{
    if(!net.lock)return;
    IOLockLock(net.lock);bool notify=net.alive && net.scan_busy;
    unsigned live=net.scan_count,requested=net.scan_requested_channels,ssid=net.ssid_bytes;
    if(notify && !error && channels){
        unsigned now=diag_ms();
        unsigned ttl=(channels==0xfeU) ? 120000U : 12000U;
        if(channels!=0xfeU)net.last_hw_scan_ms=now;
        for(unsigned i=0;i<net.cache_count && net.scan_count<LK_WIFI_SCAN_MAX;++i){
            if(now-net.cache_seen_ms[i]>ttl)continue;
            const auto &b=net.cache[i];
            if(scan_matches(b))scan_insert(b,false);
        }
    }
    net.status.results=net.scan_count;
    net.scan_busy=false;net.scan_pending=false;net.status.scan_error=error;++net.status.scan_done;
    unsigned count=net.scan_count,n2=0,n5=0;
    for(unsigned i=0;i<count;++i){if(net.bss[i].channel<=14U)++n2;else ++n5;}
    IOLockUnlock(net.lock);
    if(notify){
        IOLog("YN:scn n=%u(2g=%u/5g=%u) c=%u f=%u rc=%d live=%u cached=%u req=%u ssidlen=%u\n",
              count,n2,n5,channels,frames,error,live,count-live,requested,ssid);
        event(10);
    }
}
extern "C" void yukino_wifi_network_status(struct lk_wifi_network_status *status)
{
    if(!status)return;
    if(!net.lock){*status={};return;}
    IOLockLock(net.lock);*status=net.status;IOLockUnlock(net.lock);
}
extern "C" int yukino_wifi_network_selftest(void *provider){(void)provider;return 0;}

extern "C" int yukino_wifi_network_request(unsigned *enabled)
{
    if(!net.lock || !enabled)return 0;
    IOLockLock(net.lock);int request=net.alive && net.pending;
    if(request){*enabled=net.requested;net.pending=false;net.inflight=true;}
    IOLockUnlock(net.lock);return request;
}
extern "C" void yukino_wifi_network_complete(int error,unsigned enabled)
{
    if(!net.lock)return;
    IOLockLock(net.lock);
    if(net.inflight){net.error=error ? EIO:0;
        if(!error){
            net.state.enabled=enabled;
            if(!enabled){
                net.cache_count=net.scan_cursor=net.scan_count=net.status.results=0;
                ++net.scan_generation;
            }
        }
        net.inflight=false;net.completed=net.generation;IOLockWakeup(net.lock,&net.completed,false);}
    IOLockUnlock(net.lock);
    if(!error && net.service){net.service->setProperty("IO80211PowerState",enabled,32);event(1);}
}
extern "C" void yukino_wifi_network_stop(void)
{
    if(!net.lock)return;
    IOLockLock(net.lock);net.alive=false;net.pending=false;net.scan_pending=net.scan_busy=false;net.error=ENXIO;
    net.join_pending=false;net.tx_count=0;lk_wifi_secret_clear(&net.join,sizeof(net.join));
    IOLockWakeup(net.lock,&net.completed,false);IOLockUnlock(net.lock);
    if(net.service){net.service->setProperty("IO80211ControlReady",false);
        net.service->terminate();net.service->release();net.service=NULL;}
    if(net.interface){ifnet_detach(net.interface);net.interface=NULL;}
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
