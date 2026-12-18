/* Native MT6639 firmware/runtime owner. IO80211 station frontend is separate. */
#include <IOKit/IOService.h>
#include <lk/wifi_registry.h>
#include <IOKit/IOLib.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/thread.h>
#include <libkern/OSAtomic.h>
#include <libkern/c++/OSData.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
extern "C" {
#include <lk/wifi.h>
#include <lk/xnu_wifi.h>
unsigned long ml_io_map(unsigned long,unsigned long);
}
static volatile UInt32 wifiClaimed;
class YukinoWiFiHardware:public IO80211Controller {
    OSDeclareDefaultStructors(YukinoWiFiHardware);
    volatile UInt32 running,workerDone;
    static int cancelled(void *context) {
        return !OSCompareAndSwap(1,1,&((YukinoWiFiHardware *)context)->running);
    }
    void quiesce() {
        OSCompareAndSwap(1,0,&running);
        for(unsigned i=0;i<250 && !OSCompareAndSwap(1,1,&workerDone);++i)IOSleep(20);
        if(!OSCompareAndSwap(1,1,&workerDone))IOLog("YukinoXNU: WiFi worker shutdown timeout\n");
    }
    static void run(void *arg,wait_result_t) {
        YukinoWiFiHardware *self=(YukinoWiFiHardware *)arg;
        for(unsigned i=0;i<50;++i){
            if(cancelled(self)){OSCompareAndSwap(0,1,&self->workerDone);self->release();return;}
            IOSleep(100);
        }
        /* IOResources can match before the platform power root exists.
         * Never call the generic platform's unguarded root->addPowerChild. */
        if(IOPMrootDomain *root=IOService::getPMRootDomain())root->addPowerChild(self);
        int frontend_test=0;
        if(PE_parse_boot_argn("yukino-wifi-frontend-test",&frontend_test,sizeof(frontend_test)) && frontend_test==1){
            int e=yukino_wifi_network_selftest(self);
            if(e)panic("WiFi BSD selftest failed rc=%d",e);
        }
        struct lk_wifi_probe s={};DTEntry node;const void *value;unsigned length;
        struct lk_wifi_bundle bundle;struct lk_wifi_image ram,patch;
        s.stage=1;s.error=-1;s.cancel_context=self;s.cancelled=cancelled;
        if(SecureDTLookupEntry(NULL,"/wlan",&node)!=kSuccess ||
           SecureDTGetProperty(node,"firmware",&value,&length)!=kSuccess || length!=16)goto done;
        {lk_u64 r[2];memcpy(r,value,16);
            if(r[0]<0x40000000 || r[0]>=0x80000000 || r[1]<128 || r[1]>8*1024*1024 || r[1]>0x80000000-r[0])goto done;
            const void *p=(const void *)ml_io_map(r[0],r[1]);
            s.stage=2;
            if(!p || lk_wifi_bundle_open(p,r[1],&bundle) ||
               lk_wifi_connac_image(bundle.files[LK_WIFI_RAM-1].data,bundle.files[LK_WIFI_RAM-1].size,&ram) ||
               lk_wifi_connac_patch(bundle.files[LK_WIFI_PATCH-1].data,bundle.files[LK_WIFI_PATCH-1].size,&patch))goto done;
        }
        self->setProperty("FirmwareContainerValidated",true);
        self->setProperty("RAMRegions",ram.count,32);self->setProperty("PatchRegions",patch.count,32);
        IOLog("YukinoXNU: MT6639 firmware RAM regions=%u format=%u patch regions=%u (not downloaded)\n",ram.count,ram.format,patch.count);
        yukino_ui_wifi("WIFI: firmware checked; probing PCIe0 (network pending)");
        s.error=yukino_wifi_board_probe(&s,&bundle);
    done:
        self->setProperty("ProbeStage",s.stage,32);self->setProperty("ProbeError",(unsigned)s.error,32);
        self->setProperty("PCIVendor",s.vendor,32);self->setProperty("PCIDevice",s.device,32);
        self->setProperty("InheritedPowerPins",s.inherited,32);
        self->setProperty("LinkStatus",s.link,32);self->setProperty("FirmwareSyncRegister",s.sync,32);
        self->setProperty("ROMCodeIndex",s.rom,32);
        self->setProperty("FirmwareBootTestPassed",s.boot_test!=0);
        self->setProperty("NativeDMATransmits",s.tx,32);self->setProperty("NativeDMAReceives",s.rx,32);
        self->setProperty("RXDescriptorsObserved",s.rx_done,32);
        self->setProperty("RXValidationCode",s.rx_error,32);self->setProperty("RXDMALength",s.rx_bytes,32);
        self->setProperty("RXDeclaredLength",s.rx_declared,32);self->setProperty("RXEventHeader",s.rx_header,32);
        self->setProperty("FirmwareBytesTransferred",s.transferred,32);self->setProperty("PowerPinState",s.power,32);
        char line[112];
        snprintf(line,sizeof(line),"WIFI st=%u rc=%d D=%u F=%u TX=%u RX=%u boot=%u S=%x",s.stage,s.error,s.dma_stage,s.download_stage,s.tx,s.rx,s.boot_test,s.sync);
        if(s.error && s.rx_done)snprintf(line,sizeof(line),"WIFI st=%u rc=%d D=%u S=%x N=%u/%u H=%x E=%x v=%u",
            s.stage,s.error,s.dma_stage,s.sync,s.rx_bytes,s.rx_declared,s.rx_header,s.rx_event,s.rx_error);
        self->setProperty("RuntimeCommandReady",s.runtime_ready!=0);
        self->setProperty("RuntimeOwnsDevice",s.runtime_ready!=0);
        self->setProperty("FactoryNVRAMStage",s.nvram_stage,32);
        self->setProperty("FactoryNVRAMError",(unsigned)s.nvram_error,32);
        self->setProperty("FactoryNVRAMJournalPending",s.nvram_dirty!=0);
        self->setProperty("FactoryNVRAMValid",s.nvram_stage==5 && !s.nvram_error);
        self->setProperty("NVRAMFragmentsSubmitted",s.nvram_submitted,32);
        self->setProperty("FirmwareControlReady",s.control_ready!=0);
        self->setProperty("FirmwareControlStatus",s.command_status,32);
        self->setProperty("RadioCalibrationReady",false);
        if(s.nvram_stage==5 && !s.nvram_error){
            self->setProperty("FactoryNVRAMBytes",s.nvram.size,32);
            self->setProperty("FactoryNVRAMTags",s.nvram.tags,32);
            OSData *mac=OSData::withBytes(s.nvram.mac,6);
            if(mac){self->setProperty("FactoryMACAddress",mac);mac->release();}
        }
        if(s.runtime_ready){
            const struct lk_wifi_capability *c=&s.capability;
            self->setProperty("CapabilityTagCount",c->tags,32);
            self->setProperty("CapabilitySequence",c->sequence,32);
            self->setProperty("CapabilityUnsolicited",c->unsolicited!=0);
            self->setProperty("CapabilityKnownTags",c->known,32);
            self->setProperty("HardwareProduct",c->product,32);
            self->setProperty("FirmwareVersion",c->fw_version,32);
            self->setProperty("FirmwareBuild",c->fw_build,32);
            self->setProperty("HardwareMACValid",c->mac_valid!=0);
            if(c->mac_valid){OSData *mac=OSData::withBytes(c->mac,6);
                if(mac){self->setProperty("HardwareMACAddress",mac);mac->release();}}
            if(c->known&(1U<<8)){
                self->setProperty("SpatialStreams",c->nss,32);
                self->setProperty("Supports5GHz",c->band5!=0);
                self->setProperty("SupportsHE",c->he!=0);
                self->setProperty("SupportsEHT",c->eht!=0);
            }
            snprintf(line,sizeof(line),"WIFI runtime tags=%u NSS=%u MAC=%s NVRAM=%u/%d; network pending",c->tags,c->nss,
                c->mac_valid ? "firmware":s.nvram_stage==5 && !s.nvram_error ? "factory":"unavailable",s.nvram_stage,s.nvram_error);
        }
        IOLog("YukinoXNU: %s\n",line);yukino_ui_wifi(line);
        /* Only this worker accesses MCU rings. Native contexts and pinned
         * DMA outlive this loop; stop requests never race hardware teardown. */
        if(s.runtime_ready){
            if(s.control_ready){
                int e=yukino_wifi_network_start(self,&s);
                self->setProperty("BSDControlError",(unsigned)e,32);
                self->setProperty("BSDControlReady",e==0);
                if(!e)yukino_ui_wifi("WIFI iOS control attached; station association pending");
                else {lk_wifi_network_status status;yukino_wifi_network_status(&status);
                    snprintf(line,sizeof(line),"WIFI iOS attach FAILED stage=%u rc=%d",status.stage,e);yukino_ui_wifi(line);}
                IOLog("YukinoXNU: WiFi iOS frontend rc=%d\n",e);
            }
            unsigned ticks=0;
            while(OSCompareAndSwap(1,1,&self->running)){
                unsigned enabled;
                if(yukino_wifi_network_request(&enabled)){
                    int e=yukino_wifi_runtime_enable(&s,enabled);
                    yukino_wifi_network_complete(e,enabled);
                    if(e){s.error=e;break;}
                }
                if(yukino_wifi_network_scan_request()){
                    int e=yukino_wifi_runtime_scan(&s);
                    if(e)yukino_wifi_network_scan_complete(e,0,0);
                }
                if(yukino_wifi_network_disconnect_request())yukino_wifi_runtime_disconnect();
                {
                    lk_wifi_join join;lk_wifi_bss ap;
                    if(yukino_wifi_network_join_request(&join,&ap)){
                        int e=yukino_wifi_runtime_join(&s,&join,&ap);
                        lk_wifi_secret_clear(&join,sizeof(join));
                        if(e){lk_wifi_station_status status={};status.phase=LK_WIFI_STA_FAILED;status.error=e;status.result=2;
                            yukino_wifi_network_station(&status);}
                    }
                }
                {
                    unsigned char frame[LK_WIFI_STATION_FRAME];unsigned bytes;
                    for(unsigned i=0;i<32 && yukino_wifi_network_transmit(frame,sizeof(frame),&bytes);++i){
                        if(yukino_wifi_runtime_output(frame,bytes))break;
                    }
                }
                int e=yukino_wifi_runtime_poll(&s);
                if(e){s.error=e;break;}
                if(++ticks==250){
                    self->setProperty("RuntimeEventsReceived",s.runtime_events,32);ticks=0;
                    lk_wifi_network_status status;yukino_wifi_network_status(&status);
                    if(status.stage==4){
                        char detail[224];
                        unsigned tx=0,rx=0;yukino_wifi_runtime_data_counts(&tx,&rx);
                        snprintf(detail,sizeof(detail),"WIFI scan=%u/%u BSS=%u err=%d join=%u/%d fail=%u cmd=%u data=%u/%u\nCNM=%u/%u fw=%x air=%u/%u RX=%u auth=%u bad=%u/%u addr=%u",
                            status.scans,status.scan_done,status.results,status.scan_error,
                            status.station_phase,status.station_error,status.failed_phase,status.failed_command,tx,rx,
                            status.channel_ack,status.channel_grant,status.channel_firmware_status,status.tx_done,status.tx_status,
                            status.rx_packets,status.rx_auth,status.rx_rejected,status.rx_reject_code,status.rx_address_mismatch);
                        yukino_ui_wifi(detail);
                    }
                }
                IOSleep(20);
            }
            yukino_wifi_network_stop();
            int cleanup=yukino_wifi_board_stop();if(!s.error)s.error=cleanup;
            self->setProperty("RuntimeCommandReady",false);self->setProperty("RuntimeOwnsDevice",false);
            self->setProperty("RuntimeError",(unsigned)s.error,32);
            IOLog("YukinoXNU: WiFi runtime stopped rc=%d; DMA revoked and board restored\n",s.error);
            if(s.error)yukino_ui_wifi("WIFI runtime stopped; see kernel error log");
        }
        OSCompareAndSwap(0,1,&self->workerDone);self->release();
    }
public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE {
        running=0;workerDone=1;int enabled=0;DTEntry node;
        if(!PE_parse_boot_argn("yukino-wifi-probe",&enabled,sizeof(enabled)) || enabled!=1 ||
           SecureDTLookupEntry(NULL,"/wlan",&node)!=kSuccess || !IOService::start(provider))return false;
        if(!OSCompareAndSwap(0,1,&wifiClaimed))return false;
        setName("YukinoWiFiHardware");setProperty("WiFiNetworkingReady",false);
        /* Power-plane attachment is deferred to the worker after boot matching. */
        PMinit();
        running=1;workerDone=0;retain();thread_t thread;
        if(kernel_thread_start(run,this,&thread)!=KERN_SUCCESS){workerDone=1;running=0;PMstop();OSCompareAndSwap(1,0,&wifiClaimed);release();return false;}
        thread_deallocate(thread);registerService();return true;
    }
    void stop(IOService *provider) APPLE_KEXT_OVERRIDE {
        quiesce();PMstop();IOService::stop(provider);
    }
    void systemWillShutdown(IOOptionBits specifier) APPLE_KEXT_OVERRIDE {
        quiesce();IOService::systemWillShutdown(specifier);
    }
};
OSDefineMetaClassAndStructors(YukinoWiFiHardware,IO80211Controller);
