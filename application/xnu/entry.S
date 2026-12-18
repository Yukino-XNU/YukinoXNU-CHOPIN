#include <lk/arm64_el2.h>
#ifdef LK_DEBUG
.macro MOV64 reg, value
    movz \reg, #((\value) & 0xffff)
    movk \reg, #(((\value) >> 16) & 0xffff), lsl #16
    movk \reg, #(((\value) >> 32) & 0xffff), lsl #32
    movk \reg, #(((\value) >> 48) & 0xffff), lsl #48
.endm
#include <lk/xnu_trace_asm.h>
#endif
.text
.balign 16
.global lk_xnu_jump
.hidden lk_xnu_jump
.type lk_xnu_jump, %function
/* x0=physical entry, x1=physical boot_args, x2=reserved stack top.
 * Preconditions checked before the menu: M=C=0, little endian, other CPUs
 * OFF, complete immutable boot data. Optional debug callbacks use only the
 * reserved physical sidecar stack and preserve the handoff registers.
 */
lk_xnu_jump:
    msr daifset, #0xf
    mov x19, x0
    mov x20, x1
    mov x21, x2
#ifdef LK_DEBUG
    adrp x4, lk_xnu_handoff_args
    add x4, x4, :lo12:lk_xnu_handoff_args
    str x20, [x4]
#endif
    mov x0, x1
    msr tpidr_el1, xzr
    msr tpidr_el0, xzr
    msr tpidrro_el0, xzr
    mrs x4, CurrentEL
    cmp x4, #8
    b.eq 2f
    cmp x4, #4
    b.ne 9f
#ifdef LK_DEBUG
    adr x4, lk_xnu_handoff_vectors
    msr vbar_el1, x4
#endif
    mrs x4, sctlr_el1
    bic x4, x4, #0x1000
    dsb sy
    msr sctlr_el1, x4
    isb
    ic iallu
    dsb sy
    isb
    msr cntp_ctl_el0, xzr
    msr cntv_ctl_el0, xzr
    msr spsel, #1
    mov sp, x2
    b lk_xnu_at_el1
2:
    /* Non-VHE EL2 cold boot to EL1h. No stage-2 mappings or VM state survive.
     * Physical counter/timer remain accessible to EL1; x0 stays physical.
     */
#ifdef LK_DEBUG
    adr x4, lk_xnu_handoff_vectors
    msr vbar_el2, x4
    isb
    yukino_trace_mark 0xe0
#endif
    lk_el2_prepare x4, x5
#ifdef LK_DEBUG
    yukino_trace_mark 0xe1
#endif
    msr cntp_ctl_el0, xzr
    msr cntv_ctl_el0, xzr
    mrs x4, vbar_el2
    msr vbar_el1, x4
    mov x4, #0x0800
    movk x4, #0x30d0, lsl #16
    msr sctlr_el1, x4
    msr sp_el1, x2
    /* Land locally first: prove the exception return independently of XNU. */
    adr x4, lk_xnu_at_el1
    msr elr_el2, x4
    mov x4, #0x3c5
    msr spsr_el2, x4
    ic iallu
    dsb sy
    isb
#ifdef LK_DEBUG
    yukino_trace_mark 0xe2
#endif
    eret
lk_xnu_at_el1:
#ifdef LK_DEBUG
    yukino_trace_mark 0xe3
#endif
    mov x0, x20
    mov x1, xzr
    mov x2, xzr
    mov x3, xzr
    mov x30, xzr
    br x19
9:
    wfe
    b 9b
.size lk_xnu_jump, . - lk_xnu_jump
#ifdef LK_DEBUG
/* Fatal handoff faults cannot use EL1's possibly not-yet-mapped stack. The
 * private sidecar supplies a reserved physical stack and a screen-only sink.
 * Retired when XNU installs its own vectors, never part of the runtime ABI. */
.balign 2048
lk_xnu_handoff_vectors:
.rept 16
    b lk_xnu_handoff_fault
    .balign 128
.endr
lk_xnu_handoff_fault:
    msr daifset, #15
    adrp x20, lk_xnu_handoff_args
    add x20, x20, :lo12:lk_xnu_handoff_args
    ldr x20, [x20]
    yukino_trace_mark 255
1:  wfe
    b 1b
.data
.balign 8
lk_xnu_handoff_args:
    .quad 0
#endif
.section .note.GNU-stack, "", %progbits
