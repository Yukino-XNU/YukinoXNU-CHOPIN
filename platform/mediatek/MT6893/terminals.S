/*
 * M10c PC-coded terminal diagnostics.
 * Every terminal has its own section, alignment and symbol so linker ICF or
 * tail merging cannot collapse two outcomes onto one machine-code address.
 * The loop is: DSB SY; WFE; B <wfe>.
 */
    .macro TERMINAL name
    .section .text.terminal_\name,"ax",%progbits
    .balign 16
    .global lk_terminal_\name
    .type lk_terminal_\name,%function
lk_terminal_\name:
    dsb sy
1:  wfe
    b 1b
    .size lk_terminal_\name, .-lk_terminal_\name
    .endm

    TERMINAL fdt_or_memory_failed
    TERMINAL pmsg_bind_failed
    TERMINAL pmsg_not_ready
    TERMINAL pmsg_begin_emit_failed
    TERMINAL fb_refused
    TERMINAL fb_write_done_emit_failed
    TERMINAL fb_readback_failed
    TERMINAL fb_success
    TERMINAL other_end
    TERMINAL exception
    TERMINAL wdt_probe_refused
    TERMINAL oneshot_end
    TERMINAL oneshot_refused
    TERMINAL key_confirmed
    TERMINAL key_timeout
    TERMINAL key_refused
    TERMINAL wdt_service_end
    TERMINAL wdt_service_refused
    TERMINAL gic_end
    TERMINAL gic_refused
    TERMINAL pmsg_fallback_shown
    TERMINAL pmsg_fallback_refused
