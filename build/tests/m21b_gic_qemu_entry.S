/* QEMU-only raw arm64 Image entry. Never linked into a phone candidate. */
.section .text.boot,"ax"
.balign 8
.global _start
_start:
    b qemu_entry
    .long 0
    .quad 0x80000
    .quad __image_end - _start
    .quad 8
    .quad 0, 0, 0
    .long 0x644d5241
    .long 0
qemu_entry:
    msr daifset, #0xf
    adr x1, __stack_top
    mov sp, x1
    bl m21b_qemu_main
1:  wfe
    b 1b
