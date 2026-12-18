#pragma once

#include <lk/types.h>

#define LK_LOG_MAGIC 0x31474f4c4b4c5859ULL /* YXLKLOG1, little endian */
#ifdef LK_DEBUG
#define LK_LOG_CAPACITY 16384U
#else
#define LK_LOG_CAPACITY 4096U
#endif

/* Versioned, single-CPU diagnostic snapshot inside lk's own image allocation.
 * Valid only after init and while execution is stopped; not persistent storage.
 */
struct lk_log_record {
    lk_u64 magic;
    lk_u32 version, header_size, capacity, length;
    lk_u64 dropped;
    unsigned char text[LK_LOG_CAPACITY];
};

extern volatile struct lk_log_record lk_log_record __attribute__((visibility("hidden")));

void lk_log_init(void);
/* RAM only: usable by exception handling without touching platform MMIO. */
void lk_log_write(const char *text);
void lk_log_hex(lk_u64 value);
/* Console and RAM/pstore, unlike the exception-safe RAM-only hex routine. */
void lk_puthex(lk_u64 value);
void lk_log_dec(lk_u64 value);
void lk_putdec(lk_u64 value);
/* Optional additional console. Replays the retained prefix before attaching;
 * Debug trace lines remain in RAM/pstore and are excluded from replay.
 * sink must not call back into lk_puts. Passing NULL detaches it.
 */
/* True once a persistent console backend is bound; used by platform output
 * gating so MMIO logging only starts after the persistent path is ready. */
int lk_log_persist_ready(void);

int lk_log_attach(void (*sink)(const char *text, void *context), void *context);
/* Opt-in, single-CPU mirror into an existing Linux ramoops console zone.
 * Caller verifies physical ownership, ECC=0, layout, identity mapping and cache
 * visibility. Requires a valid existing DBGC header; replaces its old console
 * contents and replays the retained lk prefix. Never wraps or writes past the
 * supplied zone. NULL detaches. This is RAM only, including exception messages.
 */
int lk_log_persist_attach(volatile void *mapping, lk_u32 zone_size);
/* Record first, then send synchronously to the platform console and attached
 * sink. The screen sink accumulates fragments and presents completed lines.
 */
void lk_puts(const char *text);

/* Debug trace goes to RAM/pstore only, never back into a display backend.
 * Disabled builds do not evaluate arguments, including MMIO expressions.
 */
#ifdef LK_DEBUG
void lk_debug_event(const char *name, lk_u64 value);
/* Caller supplies an aligned, readable MMIO mapping. Records the address
 * before the volatile read; returns its value without any register write.
 */
lk_u32 lk_debug_mmio32(const volatile lk_u32 *address);
/* Freeze the current RAM prefix as five hex copies plus CRC32 in pstore.
 * Does not append the copies to RAM or call any display/UART backend.
 */
void lk_log_debug_snapshot(void);
#else
#define lk_debug_event(name, value) ((void)0)
#endif
