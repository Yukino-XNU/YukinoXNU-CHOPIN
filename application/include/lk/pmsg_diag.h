#pragma once

#include <lk/types.h>

/* Append-only PMSG backup diagnostics for MTK ramoops pmsg zone.
 *
 * Evidence: chopin-r-oss fs/pstore/{ram.c,ram_core.c,pmsg.c,platform.c}
 * - pmsg zone is a persistent_ram ring: header {u32 sig=0x43474244 ("DBGC"),
 *   u32 start, u32 size}, followed by zone_size-12 data bytes.
 * - writes append at the current ring start, then update start/size; existing
 *   bytes are never cleared by the kernel writer.
 * - pmsg zone is the LAST ramoops zone: base = ramoops_base + mem_size - pmsg_size.
 *
 * This module only appends framed records to an existing valid zone. It never
 * clears or re-initializes the zone, never touches dump/console/bconsole/ftrace,
 * and never writes without a valid DBGC header.
 *
 * Record framing (little endian, packed, 72 bytes):
 *   magic u32 "YPD1" | version u8 | stage u8 | flags u8 | payload_length u8
 *   sequence u32 | session u32 | crc32 u32 | ticks u64 | build[16] | payload[32]
 * crc32 is IEEE-802.3 over the record with the crc field zeroed.
 * flags bit0=1 marks the redundant copy; a limited pair (primary+duplicate) is
 * written for every record. Parser dedupes by (sequence, stage) and accepts a
 * single surviving copy.
 */
#define LK_PMSG_DIAG_MAGIC 0x31445059u        /* bytes "YPD1" */
#define LK_PMSG_DIAG_VERSION 1u
#define LK_PMSG_DIAG_PAYLOAD_MAX 32u
#define LK_PMSG_DIAG_BUILD_LEN 16u
#define LK_PMSG_DIAG_FLAG_COPY 0x01u

/* Stable stage values (same P0-P10 mapping used by the entry record). */
#define LK_PMSG_STAGE_ENTRY 0u
#define LK_PMSG_STAGE_EL 1u
#define LK_PMSG_STAGE_CACHE 2u
#define LK_PMSG_STAGE_VBAR 3u
#define LK_PMSG_STAGE_FDT 4u
#define LK_PMSG_STAGE_MEMORY 5u
#define LK_PMSG_STAGE_PSTORE 6u
#define LK_PMSG_STAGE_DISPLAY 7u
#define LK_PMSG_STAGE_WATCHDOG 8u
#define LK_PMSG_STAGE_MENU 9u
#define LK_PMSG_STAGE_EXCEPTION 0xF1u
#define LK_PMSG_STAGE_END 0xFEu
#define LK_PMSG_STAGE_FB_PROBE_BEGIN 0x30u
#define LK_PMSG_STAGE_FB_ATAG 0x31u
#define LK_PMSG_STAGE_FB_RESERVED 0x32u
#define LK_PMSG_STAGE_FB_FRAME2 0x33u
#define LK_PMSG_STAGE_FB_WRITE_BEGIN 0x34u
#define LK_PMSG_STAGE_FB_WRITE_DONE 0x35u
#define LK_PMSG_STAGE_FB_READBACK 0x36u
#define LK_PMSG_STAGE_FB_REFUSED 0x37u
#define LK_PMSG_STAGE_CONSOLE_STATUS 0x38u
#define LK_PMSG_STAGE_FB_CHECK_BEGIN 0x39u
#define LK_PMSG_STAGE_FB_CHECK_RESERVED 0x3Au
#define LK_PMSG_STAGE_FB_CHECK_MEMRESERVE 0x3Bu
#define LK_PMSG_STAGE_FB_CHECK_INVALID 0x3Cu
#define LK_PMSG_STAGE_FB_CHECK_RANGE 0x3Du
#define LK_PMSG_STAGE_FB_CHECK_BOOTDATA 0x3Eu
#define LK_PMSG_STAGE_FB_CHECK_SCTLR 0x3Fu
#define LK_PMSG_STAGE_FB_CHECK_PASSED 0x40u
#define LK_PMSG_STAGE_FB_BEGIN_EMIT_FAILED 0x41u
#define LK_PMSG_STAGE_TEXT_INIT 0x42u
#define LK_PMSG_STAGE_TEXT_BEGIN 0x43u
#define LK_PMSG_STAGE_TEXT_DONE 0x44u
#define LK_PMSG_STAGE_TEXT_READBACK 0x45u
#define LK_PMSG_STAGE_TEXT_REFUSED 0x46u
#define LK_PMSG_STAGE_TIMER_PROBE_BEGIN 0x47u
#define LK_PMSG_STAGE_TIMER_PROBE_RESULT 0x48u
#define LK_PMSG_STAGE_WDT_PROBE_BEGIN 0x49u
#define LK_PMSG_STAGE_WDT_MODE_READ_BEGIN 0x4Au
#define LK_PMSG_STAGE_WDT_MODE_READ_RESULT 0x4Bu
#define LK_PMSG_STAGE_WDT_LENGTH_READ_BEGIN 0x4Cu
#define LK_PMSG_STAGE_WDT_LENGTH_READ_RESULT 0x4Du
#define LK_PMSG_STAGE_WDT_STATUS_READ_BEGIN 0x4Eu
#define LK_PMSG_STAGE_WDT_STATUS_READ_RESULT 0x4Fu
#define LK_PMSG_STAGE_WDT_PROBE_COMPLETE 0x50u
#define LK_PMSG_STAGE_WDT_PROBE_REFUSED 0x51u

/* Watchdog record payload kinds and stop reasons. */
#define LK_PMSG_WDT_STAGE 1u
#define LK_PMSG_WDT_INIT 2u
#define LK_PMSG_WDT_KICK 3u
#define LK_PMSG_WDT_STOP 4u
#define LK_PMSG_WDT_STOP_NONE 0u
#define LK_PMSG_WDT_STOP_DEADLINE 1u
#define LK_PMSG_WDT_STOP_DISABLED 2u
#define LK_PMSG_WDT_STOP_ERROR 3u

struct lk_pmsg_diag_record {
    lk_u32 magic;
    unsigned char version;
    unsigned char stage;
    unsigned char flags;
    unsigned char payload_length;
    lk_u32 sequence;
    lk_u32 session;
    lk_u32 crc32;
    lk_u64 ticks;
    char build[LK_PMSG_DIAG_BUILD_LEN];
    unsigned char payload[LK_PMSG_DIAG_PAYLOAD_MAX];
} __attribute__((packed));
_Static_assert(sizeof(struct lk_pmsg_diag_record) == 76u, "pmsg record size");

struct lk_pmsg_wdt_payload {
    unsigned char kind;
    unsigned char kicks;
    unsigned char stop_reason;
    unsigned char flags;
    lk_u32 interval_ticks;
    lk_u32 deadline_ticks;
    lk_u32 last_kick_ticks;
    lk_u32 wdt_mode;
    lk_u32 wdt_length;
    lk_u32 wdt_status;
    lk_u32 now_ticks;
} __attribute__((packed));
_Static_assert(sizeof(struct lk_pmsg_wdt_payload) == 32u, "pmsg wdt payload size");

/* 0 on success; negative on bad arguments/refusal. Never writes if the zone
 * header is not a valid DBGC ring header. build_tag may be NULL. */
int lk_pmsg_diag_bind(volatile void *mapping, lk_u32 zone_size, const char *build_tag, lk_u32 session);
void lk_pmsg_diag_unbind(void);
int lk_pmsg_diag_emit(unsigned char stage, lk_u64 ticks, const void *payload, unsigned char payload_length);
/* Extra-fix1: bind/write readiness and submit+readback verification. */
int lk_pmsg_diag_ready(void);
int lk_pmsg_diag_emit_verified(unsigned char stage, lk_u64 ticks,
                               const void *payload, unsigned char payload_length);
int lk_pmsg_diag_emit_watchdog(unsigned char kind, lk_u64 ticks, unsigned char kicks,
                               unsigned char stop_reason, lk_u32 interval_ticks,
                               lk_u32 deadline_ticks, lk_u32 last_kick_ticks,
                               lk_u32 wdt_mode, lk_u32 wdt_length,
                               lk_u32 wdt_status, lk_u32 now_ticks);
lk_u32 lk_pmsg_diag_crc32(const void *data, lk_u32 length);
lk_u32 lk_pmsg_diag_sequence(void);
lk_u32 lk_pmsg_diag_session(void);
