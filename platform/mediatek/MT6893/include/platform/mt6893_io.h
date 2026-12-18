#pragma once

#include <lk/types.h>

/* Injectable MMIO access used by the MT6893 diagnostic drivers.
 *
 * Keeping the register access behind this interface is what makes the drivers
 * testable on the host with simulated registers: no production path may call
 * them until the corresponding hardware behaviour has been verified on the
 * device.  All three drivers are disabled by default (see mt6893_io.c notes). */
struct mt6893_io {
    void *context;
    lk_u32 (*read32)(void *context, lk_u64 address);
    void (*write32)(void *context, lk_u64 address, lk_u32 value);
};

/* 8250/16550-compatible UART, as evidenced by the downstream kernel:
 *   drivers_tty_serial_8250_8250_mtk.c -> port.type = PORT_16550,
 *   port.iotype = UPIO_MEM32, port.regshift = 2,
 *   serial@11002000 "mediatek,mt6577-uart" in mt6893.dts.
 * LK inherits the preloader's pin/clock state; this helper only polls LSR.THRE
 * and writes THR, it never reprograms clocks, pinmux or the divisor. */
#define MT6893_UART0_BASE 0x11002000ULL
#define MT6893_UART_REG_SHIFT 2u
#define MT6893_UART_THR 0x00u
#define MT6893_UART_LSR 0x14u
#define MT6893_UART_LSR_THRE (1u << 5)

/* Returns 0 when the byte was written, -1 on timeout or bad arguments. */
int mt6893_uart_putc(const struct mt6893_io *io, lk_u64 base, char ch, lk_u32 poll_limit);

/* TOPRGU watchdog.  Evidence: mt6893.dts toprgu@10007000 "mediatek,toprgu"
 * (size 0x1000, IRQ 433) and drivers_watchdog_mtk_wdt.c:
 *   WDT_MODE 0x00, WDT_RST 0x08 (RELOAD 0x1971), WDT_SWRST 0x14,
 *   WDT_MODE_EN bit0, WDT_MODE_KEY 0x22000000.
 * The helper only ever *disables* the watchdog; it never arms it, never
 * triggers a reset and never touches the reset keys. */
#define MT6893_TOPRGU_BASE 0x10007000ULL
#define MT6893_WDT_MODE 0x00u
#define MT6893_WDT_RST 0x08u
#define MT6893_WDT_MODE_EN (1u << 0)
#define MT6893_WDT_MODE_KEY 0x22000000u
#define MT6893_WDT_RST_RELOAD 0x1971u

/* 0 = disabled (or already disabled, no writes), -1 = bad arguments,
 * -2 = read-back still shows the watchdog enabled. */
int mt6893_wdt_disable(const struct mt6893_io *io, lk_u64 base, lk_u32 *mode_before);

/* MTK TRNG.  Evidence: mt6893.dts trng@1020f000 "mediatek,trng" (size 0x1000,
 * IRQ 207) and drivers_char_hw_random_mtk-rng.c:
 *   RNG_CTRL 0x00 (RNG_EN bit0, RNG_READY bit31), RNG_DATA 0x08, plus a clock.
 * This is a plain MMIO block, NOT the arm,sec-rng SMC interface the official
 * MT6985 port uses.  The driver is not wired to the loader's entropy path. */
#define MT6893_TRNG_BASE 0x1020F000ULL
#define MT6893_TRNG_CTRL 0x00u
#define MT6893_TRNG_DATA 0x08u
#define MT6893_TRNG_EN (1u << 0)
#define MT6893_TRNG_READY (1u << 31)

/* 0 = words filled, -1 = bad arguments, -2 = READY timeout,
 * -3 = quality check failed (all-zero / all-ones sample). */
int mt6893_trng_read(const struct mt6893_io *io, lk_u64 base, lk_u32 *out,
                     lk_u32 words, lk_u32 poll_limit);
