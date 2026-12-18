#include <platform/mt6893_diag.h>

/* Pure decision logic for the diagnostic UART, separated from the MMIO access
 * so it can be regression-tested on the host.
 *
 *   LCR: bit 7 (DLAB) means the divisor latch is addressed; LSR/THR are then not
 *        where the 8250 expects them, so writing would corrupt the divisor.
 *   any register reading all ones on both reads is treated as an absent or
 *        unclocked window (the usual no-response pattern).
 */

int mt6893_uart_lcr_usable(lk_u32 lcr)
{
    if (lcr == 0xFFFFFFFFu) return -3;   /* no response */
    if (lcr & (1u << 7)) return -2;      /* DLAB set: divisor mode */
    return 0;
}

int mt6893_uart_lsr_usable(lk_u32 lsr)
{
    if (lsr == 0xFFFFFFFFu) return -3;   /* no response */
    return 0;
}
