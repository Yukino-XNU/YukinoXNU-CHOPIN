#pragma once
#include <lk/types.h>

/* M10c PC-coded terminal diagnostics.  Each terminal is a separate assembly
 * function in its own section and only executes DSB + WFE loop. */
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
_Noreturn void lk_terminal_fdt_or_memory_failed(void);
_Noreturn void lk_terminal_pmsg_bind_failed(void);
_Noreturn void lk_terminal_pmsg_not_ready(void);
_Noreturn void lk_terminal_pmsg_begin_emit_failed(void);
_Noreturn void lk_terminal_fb_refused(void);
_Noreturn void lk_terminal_fb_write_done_emit_failed(void);
_Noreturn void lk_terminal_fb_readback_failed(void);
_Noreturn void lk_terminal_fb_success(void);
_Noreturn void lk_terminal_other_end(void);
_Noreturn void lk_terminal_exception(void);
_Noreturn void lk_terminal_wdt_probe_refused(void);
_Noreturn void lk_terminal_oneshot_end(void);
_Noreturn void lk_terminal_oneshot_refused(void);
_Noreturn void lk_terminal_key_confirmed(void);
_Noreturn void lk_terminal_key_timeout(void);
_Noreturn void lk_terminal_key_refused(void);
_Noreturn void lk_terminal_wdt_service_end(void);
_Noreturn void lk_terminal_wdt_service_refused(void);
_Noreturn void lk_terminal_gic_end(void);
_Noreturn void lk_terminal_gic_refused(void);
_Noreturn void lk_terminal_pmsg_fallback_shown(void);
_Noreturn void lk_terminal_pmsg_fallback_refused(void);
#endif
