/* Entry diagnostics for MT6893/chopin (diagnostic variants only).
 *
 * M9e: register contract audit.
 *
 *   lk_chopin_entry_diag             capture only, before the official checks.
 *                                    No MMIO, no stack access, no VBAR
 *                                    dependency.  Uses x6-x10 (caller-saved) and
 *                                    keeps x19-x29 untouched; no stack exists yet.
 *   lk_chopin_entry_diag_passed      mark stage 2 (called before the stack is
 *                                    set up, so it also uses only x6-x10).
 *   lk_chopin_entry_diag_before_main called after the official checks, stack
 *                                    setup, BSS clear and VBAR install.  Saves
 *                                    x0-x3 (arm64 boot arguments) and x19/x20 on
 *                                    a 48-byte frame: SP stays 16-byte aligned
 *                                    and the AAPCS callee-saved contract holds
 *                                    across the C report call.
 *   lk_chopin_entry_diag_rejected    mark the rejected stage (no stack, no
 *                                    VBAR; only caller-saved registers).
 *
 * No hook touches x21-x29 or SP except before_main, and no hook writes MMIO.
 */
.section .text.diag, "ax"
.balign 4

.macro capture_stage value
    mov x6, x30
    adr x10, mt6893_entry_record
    mov w8, #\value
    str w8, [x10, #4]
    mov x30, x6
    ret
.endm

.global lk_chopin_entry_diag
.hidden lk_chopin_entry_diag
lk_chopin_entry_diag:
    mov x6, x30
    adr x10, mt6893_entry_record
    movz w8, #0x4431
    movk w8, #0x5958, lsl #16          /* 0x59584431 = "YXD1" */
    str w8, [x10]
    mov w8, #1
    str w8, [x10, #4]                  /* stage = entry */
    mrs x8, CurrentEL
    str x8, [x10, #8]
    lsr x8, x8, #2
    cmp x8, #1
    b.eq 1f
    cmp x8, #2
    b.eq 2f
    /* Abnormal entry level: SCTLR may trap, so record "unreadable". */
    mvn x8, xzr
    b 3f
1:
    mrs x8, sctlr_el1
    b 3f
2:
    mrs x8, sctlr_el2
3:
    str x8, [x10, #16]
    stp x0, x1, [x10, #24]
    stp x2, x3, [x10, #40]
    mov x30, x6
    ret

.global lk_chopin_entry_diag_passed
.hidden lk_chopin_entry_diag_passed
.global lk_chopin_entry_capture_ready
.hidden lk_chopin_entry_capture_ready
lk_chopin_entry_capture_ready:
    mov x6, x30
    adr x10, mt6893_entry_record
    mov w8, #3
    str w8, [x10, #4]
    /* CNTPCT is read only after VBAR is installed, so a counter trap is
     * handled by the real vector table rather than escaping to EL3. */
    mrs x8, cntpct_el0
    str x8, [x10, #56]
    mov x30, x6
    ret

.global lk_chopin_entry_diag_passed
.hidden lk_chopin_entry_diag_passed
lk_chopin_entry_diag_passed:
    capture_stage 2

.global lk_chopin_entry_diag_rejected
.hidden lk_chopin_entry_diag_rejected
lk_chopin_entry_diag_rejected:
    capture_stage 0x52

#ifdef LK_CHOPIN_ENTRY_DIAGNOSTIC
.global lk_chopin_entry_diag_before_main
.hidden lk_chopin_entry_diag_before_main
lk_chopin_entry_diag_before_main:
    /* 48-byte frame: SP is 16-byte aligned at this point, 48 is a multiple of
     * 16, and every stp/ldp offset is 8-byte aligned.  x19/x20 are saved
     * because this hook is an AAPCS callee, and x0-x3 because they are the
     * arm64 boot arguments that lk_main consumes verbatim. */
    stp x19, x20, [sp, #-48]!
    stp x0, x1, [sp, #16]
    stp x2, x3, [sp, #32]
    /* QEMU-only fault scenarios: corrupt the FDT pointer/header before the
     * official checks, to exercise the invalid-FDT diagnostic paths. */
#ifdef LK_CHOPIN_QEMU_FDT_NULL
    str xzr, [sp, #16]          /* saved x0 -> null FDT pointer for lk_main */
#endif
#ifdef LK_CHOPIN_QEMU_FDT_BAD_MAGIC
    cbz x0, 90f
    mov w8, #0
    str w8, [x0]
90:
#endif
#ifdef LK_CHOPIN_QEMU_FDT_BAD_TOTAL
    cbz x0, 91f
    mov w8, #8
    str w8, [x0, #4]
91:
#endif
    mov x19, x30
    adr x10, mt6893_entry_record
    mov w8, #3
    str w8, [x10, #4]
    bl lk_chopin_entry_diag_report
    mov x30, x19
    ldp x2, x3, [sp, #32]
    ldp x0, x1, [sp, #16]
    ldp x19, x20, [sp], #48
    ret

.section .note.GNU-stack, "", %progbits
#endif
