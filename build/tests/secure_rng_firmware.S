/* QEMU-only deterministic SMC ABI fixture. Never linked into lk or XNU. */
.text
.global rng_fixture_reset
rng_fixture_reset:
    msr daifset, #0xf
    adr x0, rng_fixture_vectors
    msr vbar_el3, x0
    msr tpidr_el3, xzr
    /* Test-only NS ownership: virtual timer PPI 27 and self-IPI SGI 1. */
    mov x1, #15
    msr S3_6_C12_C12_5, x1
    isb
    msr S3_4_C12_C9_5, x1
    mov x1, #0xff
    msr S3_0_C4_C6_0, x1
    ldr x2, =0x08000000
    mov w1, #0x30
    str w1, [x2]
1:  ldr w1, [x2]
    tbnz w1, #31, 1b
    ldr x3, =0x080a0000
    str wzr, [x3, #0x14]
2:  ldr w1, [x3, #0x14]
    tbnz w1, #2, 2b
    add x3, x3, #0x10000
    ldr w1, =0x08000002
    str w1, [x3, #0x80]
    str wzr, [x3, #0xd00]
    mov w1, #0x32
    str w1, [x2]
    dsb sy
    mov x0, #(1 << 31)
    msr hcr_el2, x0
    mov x0, #3
    msr cnthctl_el2, x0
    msr cntvoff_el2, xzr
    ldr x0, =0x30d00800
    msr sctlr_el1, x0
    msr sctlr_el2, x0
    mov x0, #0x405
    msr scr_el3, x0
    ldr x0, =0x40200000
    msr elr_el3, x0
#ifdef LK_TEST_RNG_EL2
    mov x0, #0x3c9 /* NS EL2h: no resident hypervisor, like nogz. */
#else
    mov x0, #0x3c5 /* NS EL1h: resident firmware path. */
#endif
    msr spsr_el3, x0
    ldr x0, =0x40000000
    isb
    eret
.balign 2048
rng_fixture_vectors:
.set slot, 0
.rept 16
    .if slot == 8
        b rng_fixture_smc
    .else
        b rng_fixture_halt
    .endif
    .balign 128
    .set slot, slot + 1
.endr
rng_fixture_smc:
    mrs x9, esr_el3
    lsr x9, x9, #26
    cmp x9, #0x17
    b.ne rng_fixture_halt
    ldr w9, =0x84000000
    cmp w0, w9
    b.ne 3f
    mov x0, #0x10000
    eret
3:
    ldr w9, =0xc200fffe
    cmp w0, w9
    b.eq smc64_fixture
    ldr w9, =0x74726e67
    cmp w1, w9
    b.ne rng_fixture_bad
    orr x9, x2, x3
    orr x9, x9, x4
    orr x9, x9, x5
    orr x9, x9, x6
    orr x9, x9, x7
    cbnz x9, rng_fixture_bad
    ldr w9, =0x8200026a
    sub w10, w0, w9
    cmp w10, #5
    b.hi rng_fixture_bad
    cmp w10, #1
    b.eq rng_fixture_zero
    cmp w10, #2
    b.eq rng_fixture_unknown
    cmp w10, #4
    b.eq rng_fixture_ones
    mrs x9, tpidr_el3
    add x9, x9, #1
    msr tpidr_el3, x9
    cmp w10, #3
    b.ne 1f
    mov x9, #7
1:  mov x0, x9
    add x1, x9, #1
    add x2, x9, #2
    add x3, x9, #3
    cmp w10, #5
    b.ne 2f
    orr x0, x0, #0xffffffff00000000
    orr x1, x1, #0xffffffff00000000
    orr x2, x2, #0xffffffff00000000
    orr x3, x3, #0xffffffff00000000
2:  eret
smc64_fixture:
    orr x9, x4, x5
    orr x9, x9, x6
    orr x9, x9, x7
    cbnz x9, rng_fixture_bad
    ldr x9, =0x123456789abcdef0
    cmp x1, x9
    b.ne rng_fixture_bad
    ldr x9, =0xfedcba9876543210
    cmp x2, x9
    b.ne rng_fixture_bad
    ldr x9, =0x55aa33cc77ee1199
    cmp x3, x9
    b.ne rng_fixture_bad
    mov x0, #0
    eret
rng_fixture_zero:
    mov x0, #0
    mov x1, #0
    mov x2, #0
    mov x3, #0
    eret
rng_fixture_unknown:
    mov x0, #-1
    eret
rng_fixture_ones:
    mov x0, #-1
    mov x1, #-1
    mov x2, #-1
    mov x3, #-1
    eret
rng_fixture_bad:
    mov x0, #-2
    eret
rng_fixture_halt:
    wfe
    b rng_fixture_halt
.ltorg
