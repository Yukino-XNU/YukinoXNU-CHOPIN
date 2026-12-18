#include <platform/mt6893_diag.h>

/* Diagnostic-build UART backend.
 *
 * Two compile-time backends:
 *   - device (`chopin-boot`): MTK 8250/16550 at 0x11002000, regshift 2
 *     (downstream 8250_mtk.c: PORT_16550 / UPIO_MEM32 / regshift = 2).
 *   - QEMU-only (`LK_CHOPIN_DIAG_QEMU`): PL011 at 0x09000000, used to run the
 *     real diagnostic build under `qemu-system-aarch64 -M virt` and observe the
 *     entry record on a serial console.
 *
 * Safety properties for the device path:
 *   - DLAB is checked first: if LCR bit 7 is set the port is in divisor mode and
 *     LSR is not LSR, so the helper refuses to write and returns -2;
 *   - a window that reads back all ones is treated as unusable (-3) instead of
 *     being written to;
 *   - every wait is bounded;
 *   - the preloader's clock/pinmux/divisor configuration is never modified.
 * This file is only compiled into the isolated diagnostic build.
 */
#ifdef LK_CHOPIN_DIAG_QEMU
#define UART_BASE 0x09000000ULL        /* QEMU virt PL011 */
#define PL011_DR 0x00u
#define PL011_FR 0x18u
#define PL011_FR_TXFF (1u << 5)
#else
#define UART_BASE 0x11002000ULL        /* MTK 8250, regshift 2 */
#define UART_THR 0x00u
#define UART_LCR 0x0cu
#define UART_LSR 0x14u
#define UART_LSR_THRE (1u << 5)
#define UART_LCR_DLAB (1u << 7)
#endif
#define UART_POLL_LIMIT 200000u

static volatile lk_u32 *uart_reg(lk_u64 offset)
{
    return (volatile lk_u32 *)(lk_uptr)(UART_BASE + offset);
}

int mt6893_uart_hw_ready(void)
{
#ifndef LK_CHOPIN_DIAG_QEMU
    lk_u32 lcr = *uart_reg(UART_LCR);
    if (lcr == 0xFFFFFFFFu) return -3;          /* no response */
    if (lcr & UART_LCR_DLAB) return -2;         /* divisor mode, not 8N1 */
    return 0;
#else
    return *uart_reg(PL011_FR) == 0xFFFFFFFFu ? -3 : 0;
#endif
}

int mt6893_uart_hw_putc(char ch)
{
    int ready = mt6893_uart_hw_ready();
    if (ready) return ready;
#ifndef LK_CHOPIN_DIAG_QEMU
    volatile lk_u32 *lsr = uart_reg(UART_LSR);
    for (lk_u32 attempt = 0; attempt < UART_POLL_LIMIT; ++attempt) {
        lk_u32 status = *lsr;
        if (status == 0xFFFFFFFFu) return -3;
        if (status & UART_LSR_THRE) {
            *uart_reg(UART_THR) = (lk_u32)(unsigned char)ch;
            return 0;
        }
    }
    return -1;
#else
    volatile lk_u32 *fr = uart_reg(PL011_FR);
    for (lk_u32 attempt = 0; attempt < UART_POLL_LIMIT; ++attempt)
        if (!(*fr & PL011_FR_TXFF)) {
            *uart_reg(PL011_DR) = (lk_u32)(unsigned char)ch;
            return 0;
        }
    return -1;
#endif
}
