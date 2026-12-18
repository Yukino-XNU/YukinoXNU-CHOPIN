#include <lk/smp.h>
.text
.balign 4
.global lk_psci_call
.hidden lk_psci_call
.type lk_psci_call, %function
lk_psci_call:
    /* PSCI/SMCCC: x0=FID, x1=target, x2=physical entry, x3=context.
     * Function-call caller-saved registers may be clobbered by the conduit.
     */
    mov x5, x0
    mov x0, x1
    mov x1, x2
    mov x2, x3
    mov x3, x4
    cmp x5, #1
    b.eq 1f
    cmp x5, #2
    b.eq 2f
    mov x0, #-1
    ret
1:
    smc #0
    ret
2:
    hvc #0
    ret
.size lk_psci_call, . - lk_psci_call
.section .note.GNU-stack, "", %progbits
