/* Included only by our experimental XNU start.s. x20 is physical boot_args.
 * These cold-boot hooks may clobber x16/x17 and flags; all other registers,
 * the current SP and LR survive a call into the retained LK screen capsule. */
#include <lk/xnu_trace.h>

.macro yukino_trace_mark stage, mapped=0
    add x16, x20, #LK_XNU_TRACE_OFFSET
    ldr x17, [x16]
    MOV64 x16, LK_XNU_TRACE_MAGIC
    cmp x16, x17
    b.ne 99f
    add x16, x20, #LK_XNU_TRACE_OFFSET
    .if \mapped
        ldr x17, [x16, #24]
        cmp x17, #1
        b.ne 99f
    .endif
    ldr x16, [x16, #16]
    cbz x16, 99f
    mov x17, sp
    mov sp, x16
    sub sp, sp, #256
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x18, x19, [sp, #128]
    stp x20, x21, [sp, #144]
    stp x22, x23, [sp, #160]
    stp x24, x25, [sp, #176]
    stp x26, x27, [sp, #192]
    stp x28, x29, [sp, #208]
    stp x30, x17, [sp, #224]
    mov x0, #\stage
    .if \stage == 255
        mrs x1, CurrentEL
        cmp x1, #8
        b.eq 97f
        mrs x1, esr_el1
        mrs x2, elr_el1
        mrs x3, far_el1
        b 96f
97:     mrs x1, esr_el2
        mrs x2, elr_el2
        mrs x3, far_el2
96:
    .elseif \stage >= 0xe0 && \stage <= 0xe3
        mrs x1, CurrentEL
        cmp x1, #8
        b.eq 97f
        mrs x2, sctlr_el1
        mrs x3, mpidr_el1
        b 96f
97:     mrs x2, sctlr_el2
        mrs x3, hcr_el2
96:
    .elseif \stage == 0x42
        mrs x1, tcr_el1
        mrs x2, ttbr0_el1
        mrs x3, ttbr1_el1
    .else
        mov x1, xzr
        mov x2, xzr
        mov x3, xzr
    .endif
    ldr x16, [x20, #(LK_XNU_TRACE_OFFSET+8)]
    .if \stage == 255
        /* A fault in the screen sink must halt, not recursively call it. */
        str xzr, [x20, #(LK_XNU_TRACE_OFFSET+8)]
        dsb sy
    .endif
    cbz x16, 98f
    blr x16
98:
    ldp x0, x1, [sp, #0]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x18, x19, [sp, #128]
    ldp x20, x21, [sp, #144]
    ldp x22, x23, [sp, #160]
    ldp x24, x25, [sp, #176]
    ldp x26, x27, [sp, #192]
    ldp x28, x29, [sp, #208]
    ldp x30, x17, [sp, #224]
    mov sp, x17
99:
.endm

/* Add only empty slots in the EXISTING V=P L2 table. Creating another table
 * for the same L1 index would silently replace the kernel's RAM mapping.
 * No page allocation, no guessed table offset and no overwrite of valid TTEs.
 * Expanded once, in the cold entry; named labels avoid nested macro collisions. */
.macro yukino_trace_map
    add x4, x20, #LK_XNU_TRACE_OFFSET
    ldr x5, [x4]
    MOV64 x6, LK_XNU_TRACE_MAGIC
    cmp x5, x6
    b.ne Lyukino_map_done
    ldr x5, [x4, #24]
    cmp x5, #LK_XNU_TRACE_PHYSICAL
    b.eq Lyukino_map_done
    ldr x5, [x4, #32]
    cbz x5, Lyukino_map_fail
    cmp x5, #LK_XNU_TRACE_MAX
    b.hi Lyukino_map_fail
    add x6, x4, #LK_XNU_TRACE_HEADER
1:
    ldp x7, x8, [x6], #16
    tst x7, #(LK_XNU_TRACE_BLOCK-1)
    b.ne Lyukino_map_fail
    cmp x8, #3
    b.hi Lyukino_map_fail
    lsr x9, x7, #ARM_TT_L1_SHIFT
    and x9, x9, #(TTE_PGENTRIES-1)
    ldr x10, [x25, x9, lsl #TTE_SHIFT]
    and x11, x10, #3
    cmp x11, #3
    b.ne Lyukino_map_fail
    and x10, x10, #ARM_TTE_TABLE_MASK
    lsr x9, x7, #ARM_TT_L2_SHIFT
    and x9, x9, #(TTE_PGENTRIES-1)
    add x10, x10, x9, lsl #TTE_SHIFT
    ldr x11, [x10]
    cmp x8, #3
    b.eq Lyukino_map_existing_ram
    tbnz x11, #0, Lyukino_map_fail
    MOV64 x12, (ARM_TTE_TYPE_BLOCK | ARM_TTE_VALID | ARM_TTE_BLOCK_SH(SH_OUTER_MEMORY) | ARM_TTE_BLOCK_AF | ARM_TTE_BLOCK_NX | ARM_TTE_BLOCK_ATTRINDX(CACHE_ATTRINDX_WRITECOMB))
    cbz x8, 2f
    orr x12, x12, #ARM_TTE_BLOCK_PNX
    cmp x8, #2
    b.ne 2f
    MOV64 x12, (ARM_TTE_TYPE_BLOCK | ARM_TTE_VALID | ARM_TTE_BLOCK_SH(SH_OUTER_MEMORY) | ARM_TTE_BLOCK_AF | ARM_TTE_BLOCK_NX | ARM_TTE_BLOCK_PNX | ARM_TTE_BLOCK_ATTRINDX(CACHE_ATTRINDX_DISABLE))
2:
    orr x12, x12, x7
    str x12, [x10]
    b Lyukino_map_next
Lyukino_map_existing_ram:
    /* Only the separately owned framebuffer can request role 3. Equality
     * includes PA, valid/block type, WB attributes, AF and RW permissions.
     * A missing, redirected, executable-policy-modified or Device mapping
     * is refused. No widening, alias of another PA or attribute replacement. */
    MOV64 x12, ARM_TTE_BOOT_BLOCK
    orr x12, x12, x7
    cmp x11, x12
    b.ne Lyukino_map_fail
Lyukino_map_next:
    subs x5, x5, #1
    b.ne 1b
    mov x5, #1
    str x5, [x4, #24]
    b Lyukino_map_done
Lyukino_map_fail:
    yukino_trace_mark 254
    str xzr, [x4, #8] /* Disable callbacks if identity mappings were refused. */
Lyukino_map_done:
.endm
