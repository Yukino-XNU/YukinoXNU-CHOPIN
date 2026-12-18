.text
.balign 8
.global xnu_fixture_entry
.global xnu_fixture_callback
.global xnu_fixture_end
.hidden xnu_fixture_entry
.hidden xnu_fixture_callback
.hidden xnu_fixture_end
xnu_fixture_entry:
    /* Copied into the synthetic Mach-O. Capture registers BEFORE any C
     * prologue and dispatch via a literal patched only by this fixture. */
    mrs x4, CurrentEL
    mrs x5, sctlr_el1
    mrs x6, daif
    mov x7, sp
    orr x9, x1, x2
    orr x9, x9, x3
    mrs x10, tpidr_el1
    orr x9, x9, x10
    mrs x10, tpidr_el0
    orr x9, x9, x10
    mrs x10, tpidrro_el0
    orr x9, x9, x10
    mov x1, x4
    mov x2, x5
    mov x3, x6
    mov x4, x7
    mov x5, x9
    adr x16, xnu_fixture_callback
    ldr x16, [x16]
    br x16
.balign 8
xnu_fixture_callback:
    .quad 0
xnu_fixture_end:
.section .note.GNU-stack, "", %progbits
