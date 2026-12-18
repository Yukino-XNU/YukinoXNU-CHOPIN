#include <lk/boot.h>
#include <lk/fdt.h>
#include <lk/gic.h>
#include <lk/log.h>
#include <lk/cpu.h>

extern unsigned char lk_gic_test_vectors[] __attribute__((visibility("hidden")));
extern volatile lk_u64 lk_gic_test_irq_seen __attribute__((visibility("hidden")));

volatile struct lk_boot_status lk_boot_status;
_Noreturn void lk_main(lk_u64 x0, lk_u64 x1, lk_u64 x2, lk_u64 x3, lk_u64 el, lk_u64 sctlr)
{
    (void)x1; (void)x2; (void)x3; (void)sctlr;
    lk_log_init();
    lk_puts("YukinoXNU: Group1 IRQ fixture EL"); lk_putdec(el); lk_puts("\n");
    struct lk_fdt tree; struct lk_memory_range reg[2]; lk_u32 count;
    if (lk_fdt_open((const void *)(lk_uptr)x0, LK_FDT_MAX_SIZE, &tree) ||
        lk_fdt_root_resources(&tree, "arm,gic-v3", 0x08000000, reg, 2, &count) || count != 2)
        goto failed;
    struct lk_gic_test result;
    if (el != 1) {
        if (lk_gic_timer_test(reg[0], reg[1], 27, &result) != -2 ||
            lk_gic_group1_init(reg[0], reg[1], 27, 1) != 1) goto failed;
        lk_puts("YukinoXNU: IRQ fixture EL2 safely refused\n");
        goto done;
    }
    /* QEMU test setup only. Real firmware's ARE/SRE configuration is never
     * changed by the production diagnostic. QEMU starts with groups disabled. */
    volatile lk_u32 *ctl = (volatile lk_u32 *)(lk_uptr)reg[0].base;
    if (!(*ctl & 64)) {
        if (reg[1].base != 0x080a0000) goto failed;
        lk_u64 rd;
        if (lk_gicr_find((const volatile void *)(lk_uptr)reg[1].base, reg[1].size, 0, &rd)) goto failed;
        volatile lk_u32 *groups = (volatile lk_u32 *)(lk_uptr)(reg[1].base + rd + 0x10080);
        if (*groups) goto failed;
        *groups = ~0U;
        if (*groups) goto failed;
        lk_puts("YukinoXNU: IRQ fixture NS protected groups RAZ/WI\n");
        /* The EL3 fixture leaves PPI29 Secure. It must be refused, not silently
         * reassigned or mistaken for a usable NS timer. */
        if (lk_gic_timer_test(reg[0], reg[1], 29, &result) != -2 ||
            result.stage != 5 || result.detail != 5) goto failed;
    }
    if (!(*ctl & 16)) {
        if (*ctl & 3) goto failed;
        lk_u32 before = *ctl;
        if (lk_gic_timer_test(reg[0], reg[1], 27, &result) != -2 || *ctl != before) goto failed;
        *ctl |= 16;
        __asm__ volatile("dsb sy\n\tisb" ::: "memory");
    }
    lk_u64 sre;
    __asm__ volatile("mrs %0, S3_0_C12_C12_5" : "=r"(sre));
    sre |= 1;
    __asm__ volatile("msr S3_0_C12_C12_5, %0\n\tisb" :: "r"(sre) : "memory");
    /* Verify both reversible use and refusal of a predecessor's live timer. */
    for (unsigned round = 0; round < 2; ++round) {
        if (lk_gic_timer_test(reg[0], reg[1], 27, &result)) {
            lk_puts("YukinoXNU: IRQ failure stage="); lk_putdec(result.stage);
            lk_puts(" intid="); lk_putdec(result.intid); lk_puts("\n");
            lk_puts("YukinoXNU: IRQ failure detail="); lk_putdec(result.detail);
            lk_puts(" pmr="); lk_puthex(result.pmr); lk_puts("\n");
            goto failed;
        }
        if (result.intid != 27 || result.stage != 7 || result.elapsed_us < 9000 ||
            result.elapsed_us > 100000) goto failed;
    }
    __asm__ volatile("msr cntv_ctl_el0, %0\n\tisb" :: "r"(3ULL) : "memory");
    int busy = lk_gic_timer_test(reg[0], reg[1], 27, &result);
    lk_u64 timer;
    __asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(timer));
    __asm__ volatile("msr cntv_ctl_el0, xzr\n\tisb" ::: "memory");
    if (busy != -2 || result.stage != 3 || (timer & 3) != 3) goto failed;
    /* Deliberately enable another PPI. The virtual timer must time out, then
     * the correct PPI must still work after restoration. No fake IRQ injection. */
    if (!lk_gic_timer_test(reg[0], reg[1], 28, &result) || result.stage != 6 ||
        result.intid != 0xffffff || result.elapsed_us < 90000) goto failed;
    if (lk_gic_timer_test(reg[0], reg[1], 27, &result) || result.stage != 7) goto failed;
    /* Exercise the permanent setup used by XNU without the diagnostic
     * reconfiguring or restoring GIC state on its behalf. */
    if (lk_gic_group1_init(reg[0], reg[1], 32, 1) != 1 ||
        lk_gic_group1_init((struct lk_memory_range){0}, reg[1], 27, 1) != 1) goto failed;
    if (lk_gic_group1_init(reg[0], reg[1], 27, 1)) goto failed;
    lk_u64 old_vectors;
    __asm__ volatile("mrs %0, vbar_el1" : "=r"(old_vectors));
    __asm__ volatile("msr vbar_el1, %0\n\tisb" :: "r"((lk_uptr)lk_gic_test_vectors) : "memory");
    lk_u64 frequency = lk_cpu_counter_frequency();
    for (unsigned round = 0; round < 3; ++round) {
        lk_gic_test_irq_seen = ~(lk_u64)0;
        lk_u64 now;
        __asm__ volatile("mrs %0, cntvct_el0" : "=r"(now));
        __asm__ volatile("msr cntv_cval_el0, %0\n\tmsr cntv_ctl_el0, %1\n\tisb\n\tmsr daifclr, #2\n\tisb"
                         :: "r"(now + frequency / 100), "r"(1ULL) : "memory");
        lk_u64 start = lk_cpu_ticks();
        while (lk_gic_test_irq_seen == ~(lk_u64)0 && lk_cpu_ticks() - start < frequency / 10)
            __asm__ volatile("nop");
        __asm__ volatile("msr daifset, #2\n\tisb\n\tmsr cntv_ctl_el0, xzr\n\tisb" ::: "memory");
        if (lk_gic_test_irq_seen != 27) goto failed;
    }
    __asm__ volatile("msr vbar_el1, %0\n\tisb" :: "r"(old_vectors) : "memory");
    lk_puts("YukinoXNU: permanent Group1 setup PASS delivered=3\n");
    lk_puts("YukinoXNU: IRQ fixture PASS intid=27 repeated=2 busy_refused=1 timeout_restored=1\n");
    goto done;
failed:
    lk_puts("YukinoXNU: IRQ fixture FAILED\n");
done:
    for (;;) __asm__ volatile("wfe");
}
