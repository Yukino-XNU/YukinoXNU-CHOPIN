#include <lk/boot.h>
#include <lk/cpu.h>
#include <lk/log.h>
#include <lk/smp.h>
#include <lk/probe.h>
#include <lk/fdt.h>

/* Isolated QEMU fixture: eight synthetic Aff0 IDs, never a phone topology. */
volatile struct lk_boot_status lk_boot_status;
static lk_u64 next_affinity, fixture_level, fixture_fdt;
extern unsigned char __stack_top[] __attribute__((visibility("hidden")));
extern unsigned char lk_vectors[] __attribute__((visibility("hidden")));

static _Noreturn void resumed_main(void)
{
    volatile unsigned char scratch[8192]; /* Exceeds a worker's 4 KiB stack. */
    lk_u64 mpidr, stack, level, vectors;
    __asm__ volatile("mrs %0, mpidr_el1; mov %1, sp; mrs %2, CurrentEL" :
                     "=r"(mpidr), "=r"(stack), "=r"(level));
    if (level == 8) __asm__ volatile("mrs %0, vbar_el2" : "=r"(vectors));
    else __asm__ volatile("mrs %0, vbar_el1" : "=r"(vectors));
    if ((mpidr & LK_MPIDR_AFFINITY_MASK) != next_affinity || level >> 2 != fixture_level ||
        stack < (lk_uptr)__stack_top - 16384 || stack >= (lk_uptr)__stack_top ||
        vectors != (lk_uptr)lk_vectors) goto failed;
    for (lk_u32 i = 0; i < sizeof(scratch); ++i) scratch[i] = (unsigned char)i;
    for (lk_u32 i = 0; i < sizeof(scratch); ++i) if (scratch[i] != (unsigned char)i) goto failed;
    /* Prove the reclaimed stack and main exception vectors work on this CPU. */
    struct lk_fdt tree;
    lk_u64 config = 0x1234;
    if (lk_fdt_open((void *)(lk_uptr)fixture_fdt, LK_FDT_MAX_SIZE, &tree) ||
        lk_probe_dsu110(&config) != -1 || config != 0x1234) goto failed;
    lk_puts("YukinoXNU: SMP main handoff checks passed\n");
    for (;;) __asm__ volatile("wfe");
failed:
    lk_puts("YukinoXNU: SMP main handoff FAILED\n");
    for (;;) __asm__ volatile("wfe");
}

/* Firmware-quirk fixture: every CPU receives context_id=0. The production
 * entry must identify the physical CPU before choosing a stack/mailbox.
 * --wrap applies only to this isolated test image.
 */
__asm__(".text\n.balign 4\n.global __wrap_lk_secondary_entry\n"
        ".hidden __wrap_lk_secondary_entry\n__wrap_lk_secondary_entry:\n"
        "mov x0, #0\nb __real_lk_secondary_entry\n");

_Noreturn void lk_main(lk_u64 x0, lk_u64 x1, lk_u64 x2, lk_u64 x3,
                      lk_u64 level, lk_u64 sctlr)
{
    (void)x1; (void)x2; (void)x3; (void)sctlr;
    fixture_fdt = x0; fixture_level = level;
    lk_log_init();
    lk_cpu_enable_icache(level);
    lk_puts(level == 2 ? "YukinoXNU: SMP fixture EL2\n" : "YukinoXNU: SMP fixture EL1\n");
    struct lk_smp_config config = {.conduit = level == 2 ? LK_PSCI_SMC : LK_PSCI_HVC,
                                 .count = 8, .main_parts = {0xfff, 0xd07}};
    /* Reverse the slots as well: boot CPU 0 is slot 7, not slot 0. */
    for (lk_u32 i = 0; i < config.count; ++i) config.affinity[i] = 7 - i;
    struct lk_smp_result result;
    config.affinity[7] = config.affinity[6]; /* Duplicate topology must fail before CPU_ON. */
    if (lk_smp_start(&config, &result) != -2 || result.requested) goto failed;
    config.affinity[7] = 0;
    int status = lk_smp_start(&config, &result);
    if (!result.requested || !result.online || result.primary != 7 || result.main != 7 ||
        result.passed != result.online ||
        (status == 0) != (result.passed == 8)) goto failed;
    for (lk_u32 i = 0; i < 8; ++i) {
        volatile struct lk_smp_cpu *cpu = &lk_smp_cpus[i];
        if (cpu->cpu_on) {
            if ((result.online_mask | result.passed_mask) & (1U << i)) goto failed;
            continue;
        }
        if (!(result.online_mask & (1U << i)) || !(result.passed_mask & (1U << i))) goto failed;
        if (cpu->state != LK_SMP_DONE || (cpu->mpidr & LK_MPIDR_AFFINITY_MASK) != config.affinity[i] ||
            cpu->exception_level != level || (cpu->sctlr & 0x1005) != 0x1000 ||
            ((cpu->midr >> 4) & 4095) != 0xd07) goto failed;
        if (i != result.primary && (lk_smp_entry_traces[i].stage != 5 ||
            lk_smp_entry_traces[i].context ||
            (lk_smp_entry_traces[i].mpidr & LK_MPIDR_AFFINITY_MASK) != config.affinity[i])) goto failed;
    }
    lk_smp_report(&result);
    if (lk_smp_start(&config, &result) != -1) goto failed; /* No mailbox/stack reuse. */
    if ((int)(lk_u32)lk_psci_call(config.conduit, 0xc4000003, 1,
        (lk_uptr)lk_secondary_entry, 1) != -4) goto failed; /* ALREADY_ON. */
    lk_puts("YukinoXNU: SMP fixture checks passed\n");
    if (lk_smp_handoff(&result, resumed_main)) goto failed; /* Current CPU: no transfer. */
    if (lk_smp_handoff(&result, 0) != -1) goto failed;
    result.main = result.requested;
    if (lk_smp_handoff(&result, resumed_main) != -1) goto failed;
    result.main = 0;
    while (result.main < result.requested && !(result.passed_mask & (1U << result.main))) ++result.main;
    if (result.main == result.primary) goto failed;
    next_affinity = config.affinity[result.main];
    /* Claiming an unverified CPU must fail without publishing ownership. */
    lk_u32 saved = result.passed_mask;
    result.passed_mask = 0;
    if (lk_smp_handoff(&result, resumed_main) != -1) goto failed;
    result.passed_mask = saved;
    /* Reproduce a delayed C prologue: an empty stack may equal stack_top,
     * but even one aligned step above it must fail before ownership changes.
     */
    lk_u64 top = (lk_uptr)lk_secondary_stacks + ((lk_u64)(result.main + 1) << LK_SMP_STACK_SHIFT);
    lk_smp_cpus[result.main].stack_pointer = top + 16;
    if (lk_smp_handoff(&result, resumed_main) != -1) goto failed;
    lk_smp_cpus[result.main].stack_pointer = top;
    lk_smp_handoff(&result, resumed_main);
    goto failed;
failed:
    lk_puts("YukinoXNU: SMP fixture FAILED\n");
    for (;;) __asm__ volatile("wfe");
}
