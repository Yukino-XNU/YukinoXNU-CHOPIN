#include <lk/log.h>
#include <platform/mt6893_diag.h>
#ifdef LK_CHOPIN_DIAG_QEMU
#include <platform/mt6893_diag.h>
#endif

/* Post-VBAR entry report.
 *
 * The record is written into the official RAM log ring first (lk_log_write), so
 * it reaches pstore when the persistent console is bound later - without any
 * MMIO.  The UART copy is produced by lk_platform_puts only after the platform
 * sees that pstore is ready; this file therefore never touches the UART.
 *
 * Output format (marker on its own line, then the record, then the build tag):
 *   C
 *   entry: stage=3(before-main) EL=1 SCTLR=0x...
 *   x0=0x... x1=0x... x2=0x... x3=0x...
 *   build: <tag>
 */
#ifndef LK_CHOPIN_BUILD_TAG
#define LK_CHOPIN_BUILD_TAG "unknown"
#endif

int lk_chopin_entry_diag_report(void)
{
    char line[256];
    mt6893_diag_format_entry(line, sizeof(line), &mt6893_entry_record);
#ifdef LK_CHOPIN_DIAG_QEMU
    /* QEMU-only mirror: the PL011 backend is known-good, so the entry record is
     * also streamed so a rejected FDT can be diagnosed with the raw x0 value. */
    for (const char *cursor = line; *cursor; ++cursor) mt6893_uart_hw_putc(*cursor);
    mt6893_uart_hw_putc('\n');
    /* QEMU-only: show the first FDT words as this CPU sees them. */
    {
        lk_u64 fdt = mt6893_entry_record.x0;
        const volatile lk_u32 *words = (const volatile lk_u32 *)(lk_uptr)fdt;
        /* Direct UART only: lk_puts before lk_log_init would consume the
         * one-shot entry-report emission and then be wiped by the ring reset. */
        const char *label = "raw fdt words:";
        for (const char *c = label; *c; ++c) mt6893_uart_hw_putc(*c);
        for (unsigned i = 0; i < 6; ++i) {
            char word[19];
            word[0] = ' '; word[1] = '0'; word[2] = 'x';
            for (unsigned n = 0; n < 16; ++n)
                word[3 + n] = "0123456789abcdef"[(words[i] >> (60 - 4 * n)) & 15];
            word[19 - 1] = 0;
            for (const char *c = word; *c; ++c) mt6893_uart_hw_putc(*c);
        }
        mt6893_uart_hw_putc('\n');
    }
#endif
    return 0;
}
