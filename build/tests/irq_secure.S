/* QEMU-only EL3 firmware for the NS EL1 GIC diagnostic. Never linked into
 * lk or a phone image. Keep DS=0, hand SGI1 and PPIs27/28 to Non-secure, and
 * leave PPI29 Secure to exercise ownership refusal. Addresses are virt's
 * fixed GICv3/UART/RAM map, checked against its generated DTB by the test. */
.section .text, "ax"
.global irq_secure_reset
irq_secure_reset:
    msr daifset, #0xf
    mrs x1, CurrentEL
    cmp x1, #12
    b.ne 9f
    mov x1, #15
    msr S3_6_C12_C12_5, x1 /* ICC_SRE_EL3: enable lower EL system registers. */
    isb
    msr S3_4_C12_C9_5, x1 /* ICC_SRE_EL2 */
    mov x1, #0xff
    msr S3_0_C4_C6_0, x1 /* ICC_PMR_EL1: initial physical mask in NS range. */
    ldr x2, =0x08000000
    mov w1, #0x30        /* ARE_S/ARE_NS, all groups disabled. */
    str w1, [x2]
1:  ldr w1, [x2]
    tbnz w1, #31, 1b
    ldr x3, =0x080a0000
    str wzr, [x3, #0x14] /* Wake boot redistributor from Secure state. */
2:  ldr w1, [x3, #0x14]
    tbnz w1, #2, 2b
    add x3, x3, #0x10000
    ldr w1, =0x18000002
    str w1, [x3, #0x80]  /* SGI1 and PPIs27/28 Group1NS; PPI29 stays Secure. */
    str wzr, [x3, #0xd00]
    mov w1, #0x32
    str w1, [x2]
    dsb sy
3:  ldr w1, [x2]
    tbnz w1, #31, 3b
    mov x1, #(1 << 31)
    msr hcr_el2, x1
    mov x1, #3
    msr cnthctl_el2, x1
    msr cntvoff_el2, xzr
    ldr x1, =0x30d00800 /* RES1, MMU/D-cache disabled. */
    msr sctlr_el1, x1
    mov x1, #0x405      /* NS AArch64, Secure FIQ routed to EL3. */
    msr scr_el3, x1
    isb
    mov x1, #1
    msr S3_0_C12_C12_5, x1 /* NS ICC_SRE_EL1 */
    ldr x0, =0x40000000 /* QEMU's generated firmware DTB (reserved 1MiB). */
    ldr x1, =0x40200000 /* Production fixture's unchanged Image entry. */
    msr elr_el3, x1
    mov x1, #0x3c5
    msr spsr_el3, x1
    mov x1, #0
    mov x2, #0
    mov x3, #0
    isb
    eret
9:  wfe
    b 9b
.ltorg
