.text
.balign 4
#ifdef __APPLE__
#define SYMBOL _lk_smccc_smc32
.global SYMBOL
.private_extern SYMBOL
#else
#define SYMBOL lk_smccc_smc32
.global lk_smccc_smc32
.hidden lk_smccc_smc32
.type lk_smccc_smc32, %function
#endif
SYMBOL:
    cbz x2, 1f
    mrs x3, CurrentEL
    cmp x3, #4
    b.eq 3f
    cmp x3, #8
    b.ne 1f
3:
    stp x19, x30, [sp, #-16]!
    mov x19, x2
    mov w0, w0
    mov w1, w1
    mov x2, xzr
    mov x3, xzr
    mov x4, xzr
    mov x5, xzr
    mov x6, xzr
    mov x7, xzr
    smc #0
    stp x0, x1, [x19]
    stp x2, x3, [x19, #16]
    ldp x19, x30, [sp], #16
    mov w0, #0
    ret
1:
    mov w0, #-1
    ret
#ifndef __APPLE__
.size lk_smccc_smc32, . - lk_smccc_smc32
#endif

.balign 4
#ifdef __APPLE__
#define SMC64_SYMBOL _lk_smccc_smc64
.global SMC64_SYMBOL
.private_extern SMC64_SYMBOL
#else
#define SMC64_SYMBOL lk_smccc_smc64
.global SMC64_SYMBOL
.hidden SMC64_SYMBOL
.type SMC64_SYMBOL, %function
#endif
SMC64_SYMBOL:
    cbz x4, 2f
    tbz w0, #30, 2f
    mrs x5, CurrentEL
    cmp x5, #4
    b.eq 4f
    cmp x5, #8
    b.ne 2f
4:
    stp x19, x30, [sp, #-16]!
    mov x19, x4
    mov w0, w0
    mov x4, xzr
    mov x5, xzr
    mov x6, xzr
    mov x7, xzr
    smc #0
    stp x0, x1, [x19]
    stp x2, x3, [x19, #16]
    ldp x19, x30, [sp], #16
    mov w0, #0
    ret
2:
    mov w0, #-1
    ret
#ifndef __APPLE__
.size lk_smccc_smc64, . - lk_smccc_smc64
.section .note.GNU-stack, "", %progbits
#endif
