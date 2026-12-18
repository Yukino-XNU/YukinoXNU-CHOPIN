#include <lk/smp.h>
.text
.balign 64
.global lk_secondary_entry
.hidden lk_secondary_entry
.type lk_secondary_entry, %function
lk_secondary_entry:
    /* Never trust firmware context_id as a logical CPU/stack index. Derive
     * the slot from the executing CPU's real affinity before any RAM write.
     * Never run primary BSS/log/display init.
     */
    msr daifset, #0xf
    mov x15, x0
    mrs x1, CurrentEL
    lsr x1, x1, #2
    cmp x1, #1
    b.eq 1f
    cmp x1, #2
    b.ne lk_secondary_rejected
    mrs x2, sctlr_el2
    b 2f
1:
    mrs x2, sctlr_el1
2:
    tbnz x2, #0, lk_secondary_rejected
    tbnz x2, #2, lk_secondary_rejected
    mrs x3, mpidr_el1
    and x4, x3, #0xffffff
    and x5, x3, #0xff00000000
    orr x4, x4, x5
    adr x6, lk_smp_entry_count
    ldr w6, [x6]
    cbz w6, lk_secondary_rejected
    cmp w6, #LK_SMP_MAX_CPUS
    b.hi lk_secondary_rejected
    adr x7, lk_smp_entry_affinities
    mov x0, #0
6:
    ldr x8, [x7, x0, lsl #3]
    cmp x8, x4
    b.eq 7f
    add x0, x0, #1
    cmp x0, x6
    b.lo 6b
    b lk_secondary_rejected
7:
    adr x8, lk_smp_entry_primary
    ldr w8, [x8]
    cmp w0, w8
    b.eq lk_secondary_rejected /* Never overwrite the boot CPU's mailbox. */
    adr x11, lk_smp_entry_traces
    add x11, x11, x0, lsl #LK_SMP_TRACE_SHIFT
    str x3, [x11, #8]
    str x15, [x11, #16]
    str x1, [x11, #24]
    str x2, [x11, #32]
    mov x12, #1
    dsb sy
    str x12, [x11]
    dsb sy
    msr spsel, #1
    adr x9, lk_secondary_stacks
    add x10, x0, #1
    add x9, x9, x10, lsl #LK_SMP_STACK_SHIFT
    mov sp, x9
    str x9, [x11, #40]
    msr tpidr_el1, x0
    adr x9, lk_secondary_vectors
    cmp x1, #2
    b.eq 3f
    msr vbar_el1, x9
    b 4f
3:
    msr vbar_el2, x9
4:
    isb
    mov x12, #2
    dsb sy
    str x12, [x11]
    dsb sy
    bl lk_smp_secondary_main
lk_secondary_rejected:
    wfe
    b lk_secondary_rejected
.size lk_secondary_entry, . - lk_secondary_entry

/* No stack accesses after publishing: another CPU will reclaim __stack_top. */
.global lk_smp_release_main
.hidden lk_smp_release_main
.type lk_smp_release_main, %function
lk_smp_release_main:
    adr x1, lk_smp_main_target
    dsb sy
    str w0, [x1]
    dsb sy
    sev
    adr x1, lk_smp_entry_primary
    ldr w0, [x1]
    b lk_smp_park_cpu
.size lk_smp_release_main, . - lk_smp_release_main

/* Stackless for both workers and the original entry CPU. The latter's C stack
 * now belongs to the selected main CPU, so it must never call C to CPU_OFF.
 * x19 survives an SMCCC call; a successful CPU_OFF never returns.
 */
.global lk_smp_park_cpu
.hidden lk_smp_park_cpu
.type lk_smp_park_cpu, %function
lk_smp_park_cpu:
    mov w19, w0
1:
    adr x9, lk_smp_main_target
    ldr w10, [x9]
    dmb sy
    add w11, w19, #1
    cmp w10, w11
    b.eq lk_smp_enter_main
    adr x9, lk_smp_stop_requests
    ldr w10, [x9, x19, lsl #2]
    dmb sy
    cbnz w10, 2f
    wfe
    b 1b
2:
    msr daifset, #0xf
    adr x9, lk_smp_cpus
    add x9, x9, x19, lsl #7
    mov w10, #LK_SMP_STOPPING_VALUE
    str w10, [x9, #LK_SMP_STATE_OFFSET]
    dsb sy
    sev
    adr x9, lk_smp_conduit
    ldr w5, [x9]
    mov w0, #2
    movk w0, #0x8400, lsl #16 /* PSCI CPU_OFF (32-bit FID, no arguments). */
    mov x1, xzr
    mov x2, xzr
    mov x3, xzr
    cmp w5, #1
    b.eq 3f
    cmp w5, #2
    b.ne 5f
    hvc #0
    b 4f
3:
    smc #0
4:
    adr x9, lk_smp_cpus
    add x9, x9, x19, lsl #7
    str w0, [x9, #LK_SMP_CPU_OFF_OFFSET]
    mov w10, #LK_SMP_STOP_FAILED_VALUE
    str w10, [x9, #LK_SMP_STATE_OFFSET]
    dsb sy
    sev
5:
    wfe
    b 5b
.size lk_smp_park_cpu, . - lk_smp_park_cpu

.global lk_smp_enter_main
.hidden lk_smp_enter_main
.type lk_smp_enter_main, %function
lk_smp_enter_main:
    msr daifset, #0xf
    msr spsel, #1
    adr x9, __stack_top
    mov sp, x9
    adr x9, lk_vectors
    mrs x10, CurrentEL
    cmp x10, #8
    b.eq 2f
    msr vbar_el1, x9
    b 3f
2:
    msr vbar_el2, x9
3:
    isb
    b lk_smp_main_entry
.size lk_smp_enter_main, . - lk_smp_enter_main

.balign 2048
lk_secondary_vectors:
.rept 16
    b lk_secondary_exception
    .balign 128
.endr
lk_secondary_exception:
    msr daifset, #0xf
    mrs x0, tpidr_el1
    mrs x9, CurrentEL
    cmp x9, #8
    b.eq 5f
    mrs x1, esr_el1
    mrs x2, elr_el1
    mrs x3, far_el1
    b lk_smp_secondary_exception
5:
    mrs x1, esr_el2
    mrs x2, elr_el2
    mrs x3, far_el2
    b lk_smp_secondary_exception

.section .bss.secondary_stacks, "aw", %nobits
.balign 4096
.global lk_secondary_stacks
.hidden lk_secondary_stacks
lk_secondary_stacks:
.space LK_SMP_MAX_CPUS * (1 << LK_SMP_STACK_SHIFT)
.section .note.GNU-stack, "", %progbits
