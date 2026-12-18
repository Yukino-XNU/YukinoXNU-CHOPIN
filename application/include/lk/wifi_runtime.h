/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <lk/wifi.h>
struct lk_wifi_register_io {
    void *context;
    int (*read32)(void *,lk_u32,lk_u32 *);
    int (*write32)(void *,lk_u32,lk_u32);
    lk_u64 (*time_us)(void *);
    void (*delay_us)(void *,unsigned);
};
struct lk_wifi_rom {unsigned stage;lk_u32 index,own,sync;};
int lk_wifi_mt6639_rom_start(const struct lk_wifi_register_io *,struct lk_wifi_rom *);
/* exchange must own/copy the TX packet until DMA completion, serialize command
 * traffic and return a single RXD-stripped init event (NULL for scatter).
 * Normalize its byte count to exclude the stripped RXD; status-only results
 * require nine bytes, not sizeof a padded/reserved host result structure.
 * CID0 firmware scatter uses RAW bytes, not a command TXD. event==NULL
 * unambiguously selects dedicated firmware ring16.
 * No virtual address is ever used as a device DMA address by this core. */
struct lk_wifi_download_io {
    void *context;
    int (*exchange)(void *,const void *,unsigned,void *,unsigned,unsigned *);
    int (*ready)(void *);
    void (*delay_us)(void *,unsigned);
    /* Shipping START requests deferred calibration. Later initialization is
     * board-specific; this flag alone does not establish calibration state. */
    unsigned start_flags;
};
#define LK_WIFI_START_DELAY_CALIBRATION 2U
#define LK_WIFI_START_ACK_US 3000000U
#define LK_WIFI_SCATTER_SIZE 2048U
#define LK_WIFI_COMMAND_SIZE (64U+LK_WIFI_SCATTER_SIZE)
/* MT6639 ROM replies use 7 on corot (captured semaphore event); the generic
 * gen4m event header documents E000. These unpacked ROM values
 * must not be used to classify Connac3x runtime events. */
static inline int lk_wifi_event_type(unsigned type)
{return type==7 || type==0xe000;}
struct lk_wifi_download {unsigned stage,sequence,commands,bytes,status,entry,patch_skipped;};
int lk_wifi_init_packet(void *,unsigned,unsigned,unsigned,const void *,unsigned,unsigned *);
int lk_wifi_init_result(const void *,unsigned,unsigned,unsigned,unsigned *);
int lk_wifi_download(const struct lk_wifi_download_io *,const struct lk_wifi_bundle *,void *,unsigned,struct lk_wifi_download *);

/* Unified runtime wire protocol, separate from ROM init commands.
 * Production nic_connac3x_rx.h: packet-type bits plus SW-event subtype.
 * Other bits may carry flags; compare the vendor mask, not literal equality. */
static inline int lk_wifi_runtime_event_type(unsigned type)
{return (type&0x380fU)==0x3800U;}
#define LK_WIFI_RUNTIME_EVENT_MAX 4064U
struct lk_wifi_capability {
    unsigned tags,known,mac_valid,product,eco,fw_version,fw_build,sequence,unsolicited;
    unsigned ht,vht,he,eht,band5,nss,bandwidth;
    unsigned char mac[6];
};
int lk_wifi_capability_packet(void *,unsigned,unsigned,unsigned *);
/* Startup capability can be unsolicited. Vendor dispatches it by event ID,
 * not request sequence; return its real sequence/option to the caller. */
int lk_wifi_capability_result(const void *,unsigned,struct lk_wifi_capability *);
/* SETs use a correlated unified CMD_RESULT, not DMA completion. */
int lk_wifi_basic_config_packet(void *,unsigned,unsigned,unsigned *);
#define LK_WIFI_CALIBRATION_BYTES 1084U
/* Select existing factory eFuse data; no eFuse ACCESS/program command. */
int lk_wifi_calibration_packet(void *,unsigned,unsigned,unsigned *);
int lk_wifi_domain_packet(void *,unsigned,unsigned,const unsigned char *,unsigned *);
int lk_wifi_rx_filter_packet(void *,unsigned,unsigned,unsigned *);
int lk_wifi_bss_packet(void *,unsigned,unsigned,const unsigned char *,unsigned,unsigned *);
int lk_wifi_device_packet(void *,unsigned,unsigned,const unsigned char *,unsigned,unsigned *);
int lk_wifi_command_result(const void *,unsigned,unsigned,unsigned,lk_u32 *);
