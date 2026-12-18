/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <lk/types.h>
#define LK_WIFI_NVRAM_MAX 8192U
#define LK_WIFI_NVRAM_FRAGMENT 1500U
struct lk_wifi_nvram {
    unsigned size,version,peer_version,enabled,declared_size,tags,used;
    unsigned char mac[6],country[2];
};
/* Pinned shipping CFG_Wifi_File.h: fixed256 then ID/u16-length TLVs.
 * No guessing offsets, inventing identity, or accepting template MACs. */
int lk_wifi_nvram_open(const void *,unsigned,struct lk_wifi_nvram *);
/* Each fragment preserves a complete TLV; first includes the fixed header.
 * This only constructs UNI_CMD_NVRAM_SETTINGS. It does not transmit, enable
 * RF or declare calibration complete. */
int lk_wifi_nvram_packet(const void *,unsigned,unsigned index,unsigned seq,
                         void *,unsigned,unsigned *used);
