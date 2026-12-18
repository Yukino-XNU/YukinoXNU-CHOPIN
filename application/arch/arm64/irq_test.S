.section .text.lk_irq_test, "ax"
.balign 2048
.global lk_gic_test_vectors
.hidden lk_gic_test_vectors
lk_gic_test_vectors:
.set vector, 0
.rept 16
    .if vector == 1 || vector == 5
        b lk_gic_test_irq
    .else
        b lk_vectors + vector * 128
    .endif
    .balign 128
    .set vector, vector + 1
.endr

lk_gic_test_irq:
    stp x0, x1, [sp, #-32]!
    stp x2, x3, [sp, #16]
    mrs x0, S3_0_C12_C12_0 /* ICC_IAR1_EL1 */
    msr cntv_ctl_el0, xzr
    isb
    adr x1, lk_gic_test_irq_seen
    str x0, [x1]
    and x2, x0, #0xffffff
    cmp x2, #1020
    b.hs 1f
    dsb sy
    msr S3_0_C12_C12_1, x0 /* ICC_EOIR1_EL1, EOImode=0 */
    isb
1:
    mrs x0, spsr_el1
    orr x0, x0, #0x80 /* Return with IRQ masked, including unexpected IRQs. */
    msr spsr_el1, x0
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp], #32
    eret

.section .note.GNU-stack, "", %progbits
