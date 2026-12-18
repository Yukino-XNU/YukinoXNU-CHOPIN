#include <platform/mt6893_io.h>

/* MT6893 diagnostic drivers: UART, TOPRGU watchdog and TRNG.
 *
 * All three are DISABLED by default.  Nothing in the loader calls them: the
 * platform hooks in early.c keep UART output, watchdog handling and entropy
 * acquisition off until the corresponding hardware path is verified on the
 * device.  They are compiled so their register handling can be exercised by the
 * host regression with simulated registers (build/tests/chopin_drivers_test.c).
 */

static lk_u64 uart_reg(lk_u64 base, lk_u32 reg)
{
    return base + ((lk_u64)reg << MT6893_UART_REG_SHIFT);
}

int mt6893_uart_putc(const struct mt6893_io *io, lk_u64 base, char ch, lk_u32 poll_limit)
{
    if (!io || !io->read32 || !io->write32 || !base || !poll_limit) return -1;
    /* 8250: wait for the transmitter holding register to empty, then write it.
     * Every poll is bounded: an absent or unclocked UART must not hang LK. */
    for (lk_u32 attempt = 0; attempt < poll_limit; ++attempt)
        if (io->read32(io->context, uart_reg(base, MT6893_UART_LSR)) & MT6893_UART_LSR_THRE) {
            io->write32(io->context, uart_reg(base, MT6893_UART_THR),
                        (lk_u32)(unsigned char)ch);
            return 0;
        }
    return -1;
}

int mt6893_wdt_disable(const struct mt6893_io *io, lk_u64 base, lk_u32 *mode_before)
{
    if (!io || !io->read32 || !io->write32 || !base) return -1;
    lk_u32 mode = io->read32(io->context, base + MT6893_WDT_MODE);
    if (mode_before) *mode_before = mode;
    if (!(mode & MT6893_WDT_MODE_EN)) return 0;   /* already disabled: no writes */
    /* Reload once so the reset cannot fire while the mode is being rewritten,
     * then clear the enable bit with the documented key. */
    io->write32(io->context, base + MT6893_WDT_RST, MT6893_WDT_RST_RELOAD);
    io->write32(io->context, base + MT6893_WDT_MODE,
                (mode & 0xFFFFu & ~MT6893_WDT_MODE_EN) | MT6893_WDT_MODE_KEY);
    lk_u32 after = io->read32(io->context, base + MT6893_WDT_MODE);
    return (after & MT6893_WDT_MODE_EN) ? -2 : 0;
}

int mt6893_trng_read(const struct mt6893_io *io, lk_u64 base, lk_u32 *out,
                     lk_u32 words, lk_u32 poll_limit)
{
    if (!io || !io->read32 || !io->write32 || !out || !words || !base || !poll_limit) return -1;
    lk_u32 control = io->read32(io->context, base + MT6893_TRNG_CTRL);
    if (!(control & MT6893_TRNG_EN))
        io->write32(io->context, base + MT6893_TRNG_CTRL, control | MT6893_TRNG_EN);

    lk_u32 all_zero = 1, all_ones = 1;
    for (lk_u32 index = 0; index < words; ++index) {
        lk_u32 value = 0, ready = 0;
        for (lk_u32 attempt = 0; attempt < poll_limit; ++attempt) {
            if (io->read32(io->context, base + MT6893_TRNG_CTRL) & MT6893_TRNG_READY) {
                ready = 1;
                break;
            }
        }
        if (!ready) return -2;
        value = io->read32(io->context, base + MT6893_TRNG_DATA);
        out[index] = value;
        if (value) all_zero = 0;
        if (value != 0xFFFFFFFFu) all_ones = 0;
    }
    /* A dead or unclocked block typically reads back a constant.  Refuse it
     * rather than handing a predictable "seed" to the XNU handoff. */
    if (all_zero || all_ones) return -3;
    return 0;
}
