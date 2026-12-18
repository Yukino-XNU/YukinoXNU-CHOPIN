#include <lk/boot.h>
#include <lk/log.h>
#include <lk/pstore.h>
#ifdef LK_DIAGNOSTIC_PMSG
#include <lk/pmsg_diag.h>
#endif
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
#include <lk/terminal.h>
#endif

_Noreturn void lk_exception(lk_u64 esr, lk_u64 elr, lk_u64 far)
{
    lk_boot_status.esr = esr;
    lk_boot_status.elr = elr;
    lk_boot_status.far = far;
    lk_boot_status.stage = LK_STAGE_EXCEPTION;
    lk_log_write("YukinoXNU: exception esr=");
    lk_log_hex(esr);
    lk_log_write(" elr=");
    lk_log_hex(elr);
    lk_log_write(" far=");
    lk_log_hex(far);
    lk_log_write("\n");
#ifdef LK_DEBUG
    lk_debug_event("pstore.readback.status", (lk_u64)lk_pstore_console_check(
        lk_log_record.text, lk_log_record.length));
    lk_log_debug_snapshot();
#endif
#ifdef LK_DIAGNOSTIC_PMSG
    {
        lk_u64 payload[4] = {esr, elr, far, 0};
#if defined(LK_M21B_GIC_HW)
        lk_u64 current_el;
        __asm__ volatile("mrs %0, CurrentEL" : "=r"(current_el));
        if (current_el == 8) __asm__ volatile("mrs %0, spsr_el2" : "=r"(payload[3]));
        else __asm__ volatile("mrs %0, spsr_el1" : "=r"(payload[3]));
#elif defined(LK_M17_WDT_READONLY)
        __asm__ volatile("mrs %0, spsr_el1" : "=r"(payload[3]));
#endif
        (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_EXCEPTION, 0, payload, sizeof(payload));
    }
#endif
    /* Do not access the console: the fault may have originated in its MMIO. */
    __asm__ volatile("dsb sy" ::: "memory");
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
    lk_terminal_exception();
#else
    for (;;) __asm__ volatile("wfe");
#endif
}
