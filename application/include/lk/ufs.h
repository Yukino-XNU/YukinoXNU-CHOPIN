#pragma once
#include <lk/block.h>
#define LK_UFS_DMA_BYTES (0x4000U+0x100000U)
struct lk_ufs_snapshot {
    lk_u32 cap, version, enable, status, doorbell, task_doorbell, running, interrupts;
    lk_u32 ahit, list_low, list_high, uic[5];
};
struct lk_ufs_host {
    struct lk_dma_io io;
    struct lk_ufs_snapshot snapshot;
    lk_u32 timeout_us, stage, ocs, scsi_status, response, query_status;
    unsigned char tag, sense_key, asc, ascq;
    unsigned char response_code, opcode, lun, sense_format, sense_valid, sense_length, sense_from_request;
    unsigned char sense[18];
    lk_u32 response_word1, response_word2, retries, transferred;
    int ready;
    /* Optional pinned, cache-line-owned kernel buffers. Physical addresses
     * must belong to this controller's DMA domain. Fallback stays permanent.
     * If direct_active survives an error, the caller MUST keep the buffer
     * pinned: slot cancellation could not prove DMA had stopped. */
    struct {
        void *context;
        lk_u64 (*physical)(void *,const void *);
        void (*sync)(void *,void *,lk_u32,int cpu);
        lk_u32 page_size, cache_line;
    } direct;
    int direct_active;
    lk_u64 direct_bytes, bounce_bytes;
};
struct lk_ufs_device { struct lk_ufs_host *host; lk_u64 blocks; lk_u32 block_size;
    unsigned char lun, read10, write10; lk_u64 write_first, write_count; };
/* Inspect inherited state without writing registers or issuing any UPIUs. */
int lk_ufs_snapshot(const struct lk_dma_io *, struct lk_ufs_snapshot *);
/* Caller must first validate its SoC's queue mode / DMA addressing policy. */
int lk_ufs_open_inherited(struct lk_ufs_host *, const struct lk_dma_io *);
/* Read command interface: TUR, INQUIRY, REQUEST SENSE, CAPACITY and READ. */
int lk_ufs_scsi_read(struct lk_ufs_host *, unsigned char, const unsigned char *, unsigned,
                     void *, lk_u32);
/* Write transport is restricted to WRITE(10/16) and synchronous cache flush.
 * Use the bounded block callbacks, enabled only after GPT root selection. */
int lk_ufs_scsi_write(struct lk_ufs_host *,unsigned char,const unsigned char *,unsigned,const void *,lk_u32);
int lk_ufs_device_enable_writes(struct lk_ufs_device *,struct lk_block *,lk_u64,lk_u64);
int lk_ufs_device_open(struct lk_ufs_host *, unsigned char, struct lk_ufs_device *, struct lk_block *);

struct lk_ufs_uic_result { lk_u32 command, argument, result, value, interrupts, status, errors[5]; };
/* Bounded, polled link management only. No HCI/device reset or media access.
 * Allowed commands: DME/PEER_GET/SET, LINK_STARTUP and HIBERNATE_EXIT.
 * PA_PWRMODE SET additionally waits for the asynchronous power completion. */
int lk_ufs_uic(const struct lk_dma_io *, lk_u32, lk_u32, lk_u32, struct lk_ufs_uic_result *);
int lk_ufs_nop(struct lk_ufs_host *);

struct lk_ufs_link_state {
    struct lk_ufs_snapshot before;
    struct lk_ufs_uic_result uic;
    lk_u32 stage, ip_version, probe_before, probe_after;
    lk_u32 refclk_before, refclk_after, clock_ao, clock_pdn, firmware_command;
    lk_u64 firmware_result;
    lk_u32 startup_count, startup_result[3], startup_status[3], startup_probe[3];
    int restarted;
};
/* After a link/device reset: NOP handshake, set and poll fDeviceInit. */
int lk_ufs_device_init(struct lk_ufs_host *);

/* COLD is the normal kernel-driver probe; INHERITED remains diagnostic only. */
enum lk_ufs_probe_mode { LK_UFS_INHERITED=0, LK_UFS_RECOVER=1, LK_UFS_COLD=2 };

struct lk_ufs_device_info { lk_u32 spec_version, manufacturer, lun_count, enabled_luns; };
int lk_ufs_read_descriptor(struct lk_ufs_host *,unsigned,unsigned,unsigned char *,lk_u32 *);
int lk_ufs_read_device_info(struct lk_ufs_host *,struct lk_ufs_device_info *);

/* Normalize fixed (70/71) and descriptor (72/73) sense formats. */
void lk_ufs_decode_sense(struct lk_ufs_host *,const unsigned char *,unsigned);

/* START STOP UNIT, ACTIVE power condition, UFS device WLUN only; no data-out. */
int lk_ufs_device_activate(struct lk_ufs_host *);

struct lk_ufs_power_state {
    lk_u32 before, mode, rx_gear, tx_gear, rx_lanes, tx_lanes, hs_series;
    lk_u32 stage, changed;
    struct lk_ufs_uic_result uic;
};
