#include <lk/boot.h>
#include <lk/log.h>
#include <lk/probe.h>

/* Linked only into the QEMU exception fixture, never a phone boot image. */
volatile struct lk_boot_status lk_boot_status;

_Noreturn void lk_main(lk_u64 x0, lk_u64 x1, lk_u64 x2, lk_u64 x3,
                      lk_u64 exception_level, lk_u64 sctlr)
{
    (void)x0; (void)x1; (void)x2; (void)x3; (void)sctlr;
    lk_log_init();
    lk_puts(exception_level == 2 ? "YukinoXNU: exception fixture EL2\n" : "YukinoXNU: exception fixture EL1\n");
    volatile lk_u32 source=0x12345678;
    lk_u32 value=0;
    lk_u64 config=0x87654321;
    int normal=lk_probe_read32(&source,&value);
    lk_u32 normal_value=value;
    /* QEMU may permit unaligned MMU-off loads unless SCTLR.A is explicit.
     * Change it only in this isolated fixture to force a precise data abort.
     */
    lk_u64 original, aligned;
    if (exception_level==2) __asm__ volatile("mrs %0, sctlr_el2" : "=r"(original));
    else __asm__ volatile("mrs %0, sctlr_el1" : "=r"(original));
    aligned=original|2;
    if (exception_level==2) __asm__ volatile("msr sctlr_el2, %0; isb" :: "r"(aligned) : "memory");
    else __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(aligned) : "memory");
    int fault=lk_probe_read32((const volatile lk_u32 *)(lk_uptr)1,&value);
    lk_u32 half = 0xfeed;
    int half_ok = lk_probe_read16((const volatile __UINT16_TYPE__ *)&source, &half);
    lk_u32 half_value = half;
    int half_fault = lk_probe_read16((const volatile __UINT16_TYPE__ *)(lk_uptr)1, &half);
    lk_u32 written = 0;
    int write_ok = lk_probe_write32(&written, 0x6985);
    int write_fault = lk_probe_write32((volatile lk_u32 *)(lk_uptr)1, 0x1234);
    if (exception_level==2) __asm__ volatile("msr sctlr_el2, %0; isb" :: "r"(original) : "memory");
    else __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(original) : "memory");
    int dsu=lk_probe_dsu110(&config);
    if (normal || normal_value!=source || fault!=-1 || value!=source ||
        dsu!=-1 || config!=0x87654321 || half_ok || half_value != 0x5678 ||
        half_fault != -1 || half != half_value || write_ok || written != 0x6985 || write_fault != -1) {
        lk_puts("YukinoXNU: optional probe recovery FAILED normal="); lk_puthex(normal);
        lk_puts(" fault="); lk_puthex(fault); lk_puts(" value="); lk_puthex(value);
        lk_puts(" dsu="); lk_puthex(dsu); lk_puts(" config="); lk_puthex(config); lk_puts("\n");
        for (;;) __asm__ volatile("wfe");
    }
    lk_puts("YukinoXNU: optional probe recovery passed\n");
    __asm__ volatile("brk #0x123");
    for (;;) __asm__ volatile("wfe");
}
