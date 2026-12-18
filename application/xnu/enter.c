#include <lk/xnu.h>
#include <lk/boot.h>
#include <lk/log.h>
#include <lk/xnu_trace.h>
#include <lk/endian.h>

_Noreturn void lk_xnu_enter(void *context)
{
    const struct lk_xnu_boot *boot = context;
    if (!boot || !boot->ready || boot->status || boot->unavailable || !lk_smp_quiesced()) {
        lk_puts("YukinoXNU: XNU handoff refused\n");
        for (;;) __asm__ volatile("wfe");
    }
    lk_boot_status.stage = LK_STAGE_XNU;
    /* The retained screen capsule must not touch an unmapped pstore window. */
    if (lk_read_le64((const unsigned char *)(lk_uptr)boot->args + LK_XNU_TRACE_OFFSET) == LK_XNU_TRACE_MAGIC) {
        lk_puts("YukinoXNU: XNU entry="); lk_puthex(boot->entry);
        lk_puts(" args="); lk_puthex(boot->args);
        lk_puts(" RAM_window_MiB="); lk_putdec(boot->memory_size >> 20); lk_puts("\n");
        (void)lk_log_persist_attach(0, 0);
    }
    lk_puts("YukinoXNU: entering XNU\n");
    lk_xnu_jump(boot->entry, boot->args, boot->stack_top);
}
