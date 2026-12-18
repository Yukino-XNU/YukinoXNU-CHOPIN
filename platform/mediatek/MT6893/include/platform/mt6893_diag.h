#pragma once

#include <lk/types.h>

/* Entry diagnostics for the isolated `chopin-boot` build (M9b-Prep).
 *
 * State capture is separated from UART output: the record is filled at entry
 * with registers only (no MMIO, no stack), and only reported through the UART
 * after the official checks, stack setup, BSS clear and VBAR install.
 *
 * The record lives in the loader's own .scratch section and is addressed with
 * ADR (PC-relative): no physical address is assumed.
 *
 * All symbols are hidden because the loader is built with -fpie and link.ld
 * forbids GOT entries.
 */
#define MT6893_DIAG_MAGIC 0x59584431u   /* "YXD1" */
#define MT6893_DIAG_STAGE_ENTRY 1u
#define MT6893_DIAG_STAGE_PASSED 2u
#define MT6893_DIAG_STAGE_BEFORE_MAIN 3u
#define MT6893_DIAG_STAGE_REJECTED 0x52u
#define MT6893_DIAG_SCTLR_UNREADABLE (~(lk_u64)0)

/* Diagnostic phases (P0-P9).  The numbers are stable record values; code order
 * follows the official architecture and the safety dependencies, not the list
 * order.  P0-P3 are captured by entry_diag.S before the C environment exists. */
#define MT6893_DIAG_STAGE_P0_ENTRY 1u
#define MT6893_DIAG_STAGE_P1_EL 2u
#define MT6893_DIAG_STAGE_P2_CACHE 3u
#define MT6893_DIAG_STAGE_P3_VBAR 4u
#define MT6893_DIAG_STAGE_P4_FDT 5u
#define MT6893_DIAG_STAGE_P5_MEMORY 6u
#define MT6893_DIAG_STAGE_P6_PSTORE 7u
#define MT6893_DIAG_STAGE_P7_DISPLAY 8u
#define MT6893_DIAG_STAGE_P8_WATCHDOG 9u
#define MT6893_DIAG_STAGE_P9_MENU 10u

/* Record the latest reached phase in the .scratch entry record (RAM only, no
 * MMIO).  Used by platform/device diagnostic paths; never called by the default
 * (non-diagnostic) build. */
void mt6893_diag_set_stage(lk_u32 stage) __attribute__((visibility("hidden")));

struct mt6893_entry_record {
    lk_u32 magic;
    lk_u32 stage;
    lk_u64 current_el;     /* raw CurrentEL register */
    lk_u64 sctlr;          /* SCTLR_EL1/EL2, or MT6893_DIAG_SCTLR_UNREADABLE */
    lk_u64 x0, x1, x2, x3; /* bootloader arguments, unmodified */
    lk_u64 seed;           /* reserved */
};

/* Pure formatter (host-testable): renders two text lines. */
void mt6893_diag_format_entry(char *out, lk_u32 capacity,
                              const struct mt6893_entry_record *record)
    __attribute__((visibility("hidden")));

/* Post-VBAR report: formats the record and streams it over the diagnostic UART.
 * Safe to call once; never faults on an unusable port (returns non-zero). */
int lk_chopin_entry_diag_report(void) __attribute__((visibility("hidden")));

/* Implemented in entry_diag.S. */
extern struct mt6893_entry_record mt6893_entry_record
    __attribute__((visibility("hidden")));

/* Diagnostic-build UART (8250 on the device, PL011 in the QEMU-only build).
 * 0 = byte written, -1 = timeout, -2 = DLAB set (port not in 8N1 mode),
 * -3 = bus reads all-ones (unusable window). */
int mt6893_uart_hw_putc(char ch) __attribute__((visibility("hidden")));
int mt6893_uart_hw_ready(void) __attribute__((visibility("hidden")));

/* Pure UART decision logic (host-testable). */
int mt6893_uart_lcr_usable(lk_u32 lcr) __attribute__((visibility("hidden")));
int mt6893_uart_lsr_usable(lk_u32 lsr) __attribute__((visibility("hidden")));
