.text
.balign 4
.global lk_probe_read32
.hidden lk_probe_read32
lk_probe_read32:
.global lk_probe_read32_fault
.hidden lk_probe_read32_fault
lk_probe_read32_fault:
    ldr w2, [x0]
    str w2, [x1]
    mov w0, #0
    ret
.global lk_probe_read32_failed
.hidden lk_probe_read32_failed
lk_probe_read32_failed:
    mov w0, #-1
    ret

.global lk_probe_read16
.hidden lk_probe_read16
lk_probe_read16:
.global lk_probe_read16_fault
.hidden lk_probe_read16_fault
lk_probe_read16_fault:
    ldrh w2, [x0]
    str w2, [x1]
    mov w0, #0
    ret
.global lk_probe_read16_failed
.hidden lk_probe_read16_failed
lk_probe_read16_failed:
    mov w0, #-1
    ret

.global lk_probe_write32
.hidden lk_probe_write32
lk_probe_write32:
.global lk_probe_write32_fault
.hidden lk_probe_write32_fault
lk_probe_write32_fault:
    str w1, [x0]
    dsb sy
    mov w0, #0
    ret
.global lk_probe_write32_failed
.hidden lk_probe_write32_failed
lk_probe_write32_failed:
    mov w0, #-1
    ret

.global lk_probe_dsu110
.hidden lk_probe_dsu110
lk_probe_dsu110:
.global lk_probe_dsu110_fault
.hidden lk_probe_dsu110_fault
lk_probe_dsu110_fault:
    mrs x1, S3_0_C15_C3_0
    str x1, [x0]
    mov w0, #0
    ret
.global lk_probe_dsu110_failed
.hidden lk_probe_dsu110_failed
lk_probe_dsu110_failed:
    mov w0, #-1
    ret
.section .note.GNU-stack, "", %progbits
