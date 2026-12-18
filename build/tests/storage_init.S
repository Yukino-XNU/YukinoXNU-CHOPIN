/* Minimal Darwin EL0 PID 1. No dyld, libc or Apple launchd code. */
.text
.globl _start
.p2align 2
_start:
    mov x9, sp
    and x9, x9, #~15
    mov sp, x9
    sub sp, sp, #16
    mov x16, #20                 // getpid
    svc #0x80
    b.cs failed
    cmp x0, #1
    b.ne failed
    adr x0, console
    mov x1, #2                  // O_RDWR
    mov x2, #0
    mov x16, #5                 // open
    svc #0x80
    b.cs failed
    mov x19, x0
    bl storage_test
    adr x1, storage_ready
    adr x2, storage_end
    sub x2, x2, x1
    bl output
    adr x1, ready
    adr x2, heartbeat
    sub x2, x2, x1
    bl output
sleep:
    mov x9, #5
    str x9, [sp]                // select may modify its timeval; reset each time
    str xzr, [sp, #8]
    mov x0, #0
    mov x1, #0
    mov x2, #0
    mov x3, #0
    mov x4, sp
    mov x16, #93                // select, blocking in the real kernel
    svc #0x80
    b.cs sleep                  // retry interrupted sleep
    adr x1, heartbeat
    adr x2, message_end
    sub x2, x2, x1
    bl output
    b sleep
output:
    mov x20, x1
    mov x21, x2
write_more:
    mov x0, x19
    mov x1, x20
    mov x2, x21
    mov x16, #4                 // write; handle short writes
    svc #0x80
    b.cs failed
    cbz x0, failed
    cmp x0, x21
    b.hi failed
    add x20, x20, x0
    subs x21, x21, x0
    b.ne write_more
    ret
failed:
    mov x0, #42
    mov x16, #1                 // intentional init-exit panic gives an error report
    svc #0x80
    b failed
storage_test:
    str x30, [sp, #-160]!
    // Explicitly remount only this QEMU test root, initially mounted read-only.
    stp xzr, xzr, [sp, #64]
    stp xzr, xzr, [sp, #80]
    stp xzr, xzr, [sp, #96]
    adr x9, storage_device
    str x9, [sp, #64]
    mov x9, #-1
    str x9, [sp, #72]           // uid/gid unchanged
    str x9, [sp, #80]           // mask/encoding unchanged
    str x9, [sp, #88]           // timezone unchanged
    adr x0, storage_type
    adr x1, storage_root
    mov x2, #0x10000           // MNT_UPDATE, clear MNT_RDONLY
    add x3, sp, #64
    mov x16, #167              // mount
    svc #0x80
    b.cs failed
    adr x0, storage_path
    mov x1, #0x602             // O_RDWR | O_CREAT | O_TRUNC (Darwin)
    mov x2, #0x180             // 0600
    mov x16, #5
    svc #0x80
    b.cs failed
    mov x22, x0
    adr x1, storage_data
    mov x2, #32
    mov x16, #4
    svc #0x80
    b.cs failed
    cmp x0, #32
    b.ne failed
    mov x0, x22
    mov x16, #95               // fsync
    svc #0x80
    b.cs failed
    mov x0, x22
    mov x1, #51                // F_FULLFSYNC: including the drive cache
    mov x2, #0
    mov x16, #92
    svc #0x80
    b.cs failed
    mov x0, x22
    mov x16, #6
    svc #0x80
    b.cs failed
    adr x0, storage_path
    mov x1, #0
    mov x2, #0
    mov x16, #5
    svc #0x80
    b.cs failed
    mov x22, x0
    add x1, sp, #16
    mov x2, #32
    mov x16, #3
    svc #0x80
    b.cs failed
    cmp x0, #32
    b.ne failed
    adr x9, storage_data
    add x10, sp, #16
    mov x11, #32
1:
    ldrb w12, [x9], #1
    ldrb w13, [x10], #1
    cmp w12, w13
    b.ne failed
    subs x11, x11, #1
    b.ne 1b
    mov x0, x22
    mov x16, #6
    svc #0x80
    b.cs failed
    ldr x30, [sp], #160
    ret
storage_type:
    .asciz "hfs"
storage_root:
    .asciz "/"
storage_device:
    .asciz "/dev/yukino0"
storage_path:
    .asciz "/yukino-storage-test"
storage_data:
    .ascii "YukinoXNU block persistence OK!\n"
storage_ready:
    .ascii "Yukino init: native block write/read/fullsync passed\n"
storage_end:
console:
    .asciz "/dev/console"
ready:
    .ascii "Yukino init: EL0 PID 1 console ready\n"
heartbeat:
    .ascii "Yukino init: timer sleep returned\n"
message_end:
