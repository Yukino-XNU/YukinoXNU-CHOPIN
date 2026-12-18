/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <lk/types.h>
#define LK_WIFI_SCAN_MAX 64U
#define LK_WIFI_SCAN_IE_MAX 1024U
#define LK_WIFI_SCAN_IOS_BYTES 1164U
struct lk_wifi_bss {
    unsigned channel,ssid_bytes,ie_bytes,rate_count;
    int rssi;
    unsigned short interval,capability;
    unsigned char bssid[6],ssid[32],rates[15],ies[LK_WIFI_SCAN_IE_MAX];
};
/* Listen-only 2.4 GHz channels1..11. No RF transmissions, random MACs, or
 * invented BSS entries. Wider/active scans need regulatory/calibration work. */
int lk_wifi_scan_packet(void *,unsigned,unsigned,unsigned *);
int lk_wifi_scan_cancel_packet(void *,unsigned,unsigned,unsigned,unsigned *);
int lk_wifi_scan_done(const void *,unsigned,unsigned,unsigned *);
/* Connac3x RXD, groups4/1/2/3/5 and raw beacon/probe-response IE validation. */
int lk_wifi_scan_frame(const void *,unsigned,struct lk_wifi_bss *);
/* iOS20H392 inline IE ABI, independently checked against its scan decoder. */
int lk_wifi_scan_ios(const struct lk_wifi_bss *,void *,unsigned,unsigned *);
