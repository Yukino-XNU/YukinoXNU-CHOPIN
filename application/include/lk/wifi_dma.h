/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <lk/wifi_runtime.h>
#define LK_WIFI_DMA_BYTES 0x100000U
#define LK_WIFI_TX_COUNT 16U
#define LK_WIFI_RX_COUNT 128U
/* All DMA memory is exclusively owned and pinned for the queue lifetime.
 * sync(cpu=0) publishes CPU writes; sync(cpu=1) invalidates stale CPU lines.
 * RX descriptors are returned in 128-byte groups, never a partial cache line.
 * The current profile supports cache lines <=128 bytes and 32-bit DMA only. */
struct lk_wifi_dma_io {
    struct lk_wifi_register_io regs;
    void *context,*memory;lk_u64 physical;unsigned bytes,cache_line;
    void (*sync)(void *,unsigned,unsigned,int);
    int (*bus_master)(void *,int);
};
struct lk_wifi_dma {
    struct lk_wifi_dma_io io;
    unsigned stage,active,failed,runtime,tx_head[2],rx_head,tx,rx,discarded;
    lk_u32 glo,interrupts,last_descriptor,last_tx_ring;
    unsigned rx_done,rx_error,rx_bytes,rx_declared;
    lk_u32 rx_descriptor[4],rx_words[16];
    unsigned management,management_head[2],management_received;
};
int lk_wifi_dma_start(const struct lk_wifi_dma_io *,struct lk_wifi_dma *);
int lk_wifi_dma_exchange(void *,const void *,unsigned,void *,unsigned,unsigned *);
int lk_wifi_dma_stop(struct lk_wifi_dma *);

/* Serialized by the native owner. Successful firmware ACK+ready must precede
 * begin; init/scatter submissions are forbidden after transition. */
int lk_wifi_dma_runtime_begin(struct lk_wifi_dma *);
int lk_wifi_dma_runtime_exchange(struct lk_wifi_dma *,const void *,unsigned,void *,unsigned,unsigned *);
/* Only fixed WSYS/basic and DEVINFO/active packets; caller validates status. */
int lk_wifi_dma_control_exchange(struct lk_wifi_dma *,const void *,unsigned,void *,unsigned,unsigned *);
/* Fixed shipping NVRAM SET, command ring15, no ACK requested. Success means
 * TX DMA completion only; never firmware calibration or RF readiness. */
int lk_wifi_dma_nvram_send(struct lk_wifi_dma *,const void *,unsigned);
/* Return0 for an RXD-stripped event,1 empty,2 ignored RX,3 an intact
 * management RXD/frame. The owner must dispatch3 before parsing events. */
int lk_wifi_dma_runtime_poll(struct lk_wifi_dma *,void *,unsigned,unsigned *);
/* Scan RX uses pinned AP data rings4/5, separate from MCU event ring6. */
int lk_wifi_dma_management_begin(struct lk_wifi_dma *);
int lk_wifi_dma_management_poll(struct lk_wifi_dma *,void *,unsigned,unsigned *);
int lk_wifi_dma_scan_send(struct lk_wifi_dma *,const void *,unsigned);
struct lk_wifi_station;
int lk_wifi_dma_station_command(struct lk_wifi_dma *,const struct lk_wifi_station *,unsigned,unsigned,void *,unsigned);
int lk_wifi_dma_station_frame(struct lk_wifi_dma *,const void *,unsigned,int,int,void *,unsigned);
