/* SPDX-License-Identifier: GPL-2.0-only
 * Chopin (MT6893/MT6635 SoC3.0) YukinoWiFiHardware owner for iOS IO80211Interface (en0).
 */
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <lk/wifi_registry.h>
#include <kern/thread.h>
#include <libkern/OSAtomic.h>
#include <libkern/c++/OSData.h>
#include <pexpert/device_tree.h>
#include <string.h>

extern "C" {
#include <lk/xnu_wifi.h>
void yukino_chopin_wifi_set_net_rc(int rc);
}
#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static volatile UInt32 gChopinWifiClaimed;

class YukinoWiFiHardware : public IO80211Controller {
    OSDeclareDefaultStructors(YukinoWiFiHardware);
    volatile UInt32 running, workerDone;

    static int cancelled(void *context) {
        return !OSCompareAndSwap(1, 1, &((YukinoWiFiHardware *)context)->running);
    }

    void quiesce() {
        OSCompareAndSwap(1, 0, &running);
        for (unsigned i = 0; i < 150 && !OSCompareAndSwap(1, 1, &workerDone); ++i)
            IOSleep(20);
    }

    static void __attribute__((minsize)) run(void *arg, wait_result_t) {
        YukinoWiFiHardware *self = (YukinoWiFiHardware *)arg;
        for (unsigned i = 0; i < 20; ++i) {
            if (cancelled(self)) {
                OSCompareAndSwap(0, 1, &self->workerDone);
                self->release();
                return;
            }
            IOSleep(100);
        }
        if (IOPMrootDomain *root = IOService::getPMRootDomain())
            root->addPowerChild(self);

        struct lk_wifi_probe s = {};
        s.cancel_context = self;
        s.cancelled = cancelled;
        s.error = yukino_wifi_board_probe(&s, NULL);
        self->setProperty("ProbeStage", s.stage, 32);
        self->setProperty("ProbeError", (unsigned)s.error, 32);
        self->setProperty("RuntimeCommandReady", s.runtime_ready != 0);
        self->setProperty("FirmwareControlReady", s.control_ready != 0);

        if (s.runtime_ready) {
            if (s.capability.mac_valid) {
                OSData *mac = OSData::withBytes(s.capability.mac, 6);
                if (mac) { self->setProperty("HardwareMACAddress", mac); mac->release(); }
            }
            int netrc = yukino_wifi_network_start(self, &s);
            yukino_chopin_wifi_set_net_rc(netrc);
            self->setProperty("BSDControlReady", netrc == 0);
            IOLog("YukinoXNU: Chopin WiFi en0 attach rc=%d\n", netrc);

            unsigned ticks = 0;
            unsigned burst_ticks = 0;
            while (OSCompareAndSwap(1, 1, &self->running)) {
                unsigned enabled = 0;
                if (yukino_wifi_network_request(&enabled)) {
                    int e = yukino_wifi_runtime_enable(&s, enabled);
                    yukino_wifi_network_complete(e, enabled);
                }
                if (yukino_wifi_network_scan_request()) {
                    int e = yukino_wifi_runtime_scan(&s);
                    if (e)
                        yukino_wifi_network_scan_complete(e, 0, 0);
                }
                if (yukino_wifi_network_disconnect_request())
                    yukino_wifi_runtime_disconnect();
                {
                    struct lk_wifi_join join;
                    struct lk_wifi_bss ap;
                    if (yukino_wifi_network_join_request(&join, &ap)) {
                        int e = yukino_wifi_runtime_join(&s, &join, &ap);
                        lk_wifi_secret_clear(&join, sizeof(join));
                        if (e) {
                            struct lk_wifi_station_status st = {};
                            st.phase = LK_WIFI_STA_FAILED;
                            st.error = e;
                            st.result = 2;
                            yukino_wifi_network_station(&st);
                        }
                    }
                }
                int poll_rc = 0;
                for (unsigned round = 0; round < 16; ++round) {
                    unsigned char frame[LK_WIFI_STATION_FRAME];
                    unsigned bytes = 0;
                    unsigned tx_sent = 0;
                    if (!yukino_wifi_runtime_tx_paused()) {
                        for (unsigned i = 0; i < 32 && yukino_wifi_network_transmit(frame, sizeof(frame), &bytes); ++i) {
                            if (yukino_wifi_runtime_output(frame, bytes))
                                break;
                            ++tx_sent;
                        }
                    } else {
                        burst_ticks = 25;
                    }
                    poll_rc = yukino_wifi_runtime_poll(&s);
                    if (tx_sent > 0 || poll_rc >= 2) {
                        burst_ticks = 25;
                    } else {
                        break;
                    }
                }
                if (++ticks >= 250) {
                    ticks = 0;
                    self->setProperty("RuntimeEventsReceived", s.runtime_events, 32);
                }
                if (poll_rc == 1 || burst_ticks > 0) {
                    if (burst_ticks > 0)
                        --burst_ticks;
                    yukino_wifi_network_wait(1);
                } else {
                    yukino_wifi_network_wait(8);
                }
            }
            yukino_wifi_network_stop();
            (void)yukino_wifi_board_stop();
        }
        OSCompareAndSwap(0, 1, &self->workerDone);
        self->release();
    }

public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE {
        running = 0;
        workerDone = 1;
        DTEntry node;
        const void *dtv = NULL;
        unsigned dtl = 0;
        if (SecureDTLookupEntry(NULL, "/yukino-connsys", &node) != kSuccess)
            return false;
        if (SecureDTLookupEntry(NULL, "/yukino-storage", &node) != kSuccess ||
            SecureDTGetProperty(node, "compatible", &dtv, &dtl) != kSuccess ||
            dtl != sizeof("mediatek,mt6893-ufshci") ||
            memcmp(dtv, "mediatek,mt6893-ufshci", dtl) != 0)
            return false;
        if (!IOService::start(provider))
            return false;
        if (!OSCompareAndSwap(0, 1, &gChopinWifiClaimed))
            return false;
        setName("YukinoWiFiHardware");
        setProperty("WiFiNetworkingReady", false);
        PMinit();
        running = 1;
        workerDone = 0;
        retain();
        thread_t thread;
        if (kernel_thread_start(run, this, &thread) != KERN_SUCCESS) {
            workerDone = 1;
            running = 0;
            PMstop();
            OSCompareAndSwap(1, 0, &gChopinWifiClaimed);
            release();
            return false;
        }
        thread_deallocate(thread);
        registerService();
        return true;
    }

    void stop(IOService *provider) APPLE_KEXT_OVERRIDE {
        quiesce();
        PMstop();
        IOService::stop(provider);
    }

    void systemWillShutdown(IOOptionBits specifier) APPLE_KEXT_OVERRIDE {
        quiesce();
        IOService::systemWillShutdown(specifier);
    }
};

OSDefineMetaClassAndStructors(YukinoWiFiHardware, IO80211Controller);
#if defined(__clang__)
#pragma clang attribute pop
#endif
