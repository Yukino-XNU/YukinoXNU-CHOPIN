#include <lk/smp.h>
#include <lk/cpu.h>
#include <lk/log.h>

#define PSCI_VERSION 0x84000000U
#define PSCI_CPU_ON64 0xc4000003U
#define PSCI_AFFINITY_INFO64 0xc4000004U
#define STACK_GUARD 0x59554b494e4f534dULL
#define SELFTEST_STEPS 4096U

volatile struct lk_smp_cpu lk_smp_cpus[LK_SMP_MAX_CPUS];
volatile lk_u64 lk_smp_entry_affinities[LK_SMP_MAX_CPUS];
volatile lk_u32 lk_smp_entry_count, lk_smp_entry_primary;
volatile struct lk_smp_entry_trace lk_smp_entry_traces[LK_SMP_MAX_CPUS];
static volatile lk_u32 phase;
static lk_u32 expected_el, expected_frequency;
static int started;
volatile lk_u32 lk_smp_main_target __attribute__((visibility("hidden")));
volatile lk_u32 lk_smp_stop_requests[LK_SMP_MAX_CPUS] __attribute__((visibility("hidden")));
volatile lk_u32 lk_smp_conduit __attribute__((visibility("hidden")));
static lk_u32 retired_mask, retired_main;
static int stop_started, stopped;
static void (* volatile main_continuation)(void);
_Noreturn void lk_smp_release_main(lk_u32 target) __attribute__((visibility("hidden")));
_Noreturn void lk_smp_enter_main(void) __attribute__((visibility("hidden")));
_Noreturn void lk_smp_park_cpu(lk_u32 slot) __attribute__((visibility("hidden")));

_Noreturn void lk_smp_main_entry(void) __attribute__((visibility("hidden")));
_Noreturn void lk_smp_main_entry(void)
{
    main_continuation();
    for (;;) __asm__ volatile("wfe");
}

static void barrier(void) { __asm__ volatile("dmb sy" ::: "memory"); }
static void publish(volatile struct lk_smp_cpu *cpu, lk_u32 state)
{
    barrier();
    cpu->state = state;
    __asm__ volatile("dsb sy; sev" ::: "memory");
}
static lk_u32 state_of(volatile struct lk_smp_cpu *cpu)
{
    lk_u32 state = cpu->state;
    barrier();
    return state;
}
static lk_u64 checksum(lk_u64 affinity)
{
    lk_u64 value = affinity ^ 0x59554b494e4f584eULL;
    for (lk_u32 i = 0; i < SELFTEST_STEPS; ++i) {
        value ^= value << 13;
        value ^= value >> 7;
        value ^= value << 17;
        value += i;
    }
    return value;
}
static volatile lk_u64 *stack_guard(lk_u32 index)
{
    return (volatile lk_u64 *)(lk_secondary_stacks + ((lk_uptr)index << LK_SMP_STACK_SHIFT));
}
static int stack_valid(lk_u32 index, lk_u64 pointer)
{
    lk_u64 base = (lk_uptr)stack_guard(index);
    /* A downward-growing empty stack legitimately points at its upper end.
     * LLVM can postpone the C prologue until after this validation.
     */
    return pointer >= base + 16 && pointer <= base + (1U << LK_SMP_STACK_SHIFT) &&
           !(pointer & 15) && *stack_guard(index) == (STACK_GUARD ^ index);
}

static int identity_valid(lk_u32 index, lk_u32 primary)
{
    volatile struct lk_smp_cpu *cpu = &lk_smp_cpus[index];
    return (cpu->mpidr & LK_MPIDR_AFFINITY_MASK) == cpu->target &&
           cpu->exception_level == expected_el && (cpu->sctlr & 0x1005) == 0x1000 &&
           (index == primary || stack_valid(index, cpu->stack_pointer));
}

_Noreturn void lk_smp_secondary_exception(lk_u64 slot, lk_u64 esr, lk_u64 elr, lk_u64 far)
{
    /* Secondary faults never touch the shared console/pstore or primary status. */
    if (slot < LK_SMP_MAX_CPUS) {
        volatile struct lk_smp_cpu *cpu = &lk_smp_cpus[slot];
        cpu->esr = esr; cpu->elr = elr; cpu->far = far;
        publish(cpu, LK_SMP_FAULT);
    }
    for (;;) __asm__ volatile("wfe");
}

_Noreturn void lk_smp_secondary_main(lk_u64 slot, lk_u64 level, lk_u64 sctlr)
{
    lk_smp_entry_traces[slot].stage = 3;
    volatile struct lk_smp_cpu *cpu = &lk_smp_cpus[slot];
    lk_u64 mpidr, midr, stack;
    __asm__ volatile("mrs %0, mpidr_el1; mrs %1, midr_el1; mov %2, sp" :
                     "=r"(mpidr), "=r"(midr), "=r"(stack));
    cpu->mpidr = mpidr; cpu->midr = midr; cpu->exception_level = level;
    cpu->sctlr = sctlr; cpu->stack_pointer = stack;
    barrier();
    if ((mpidr & LK_MPIDR_AFFINITY_MASK) != cpu->target || level != expected_el ||
        (sctlr & 5) || !stack_valid((lk_u32)slot, stack) ||
        lk_cpu_counter_frequency() != expected_frequency) {
        publish(cpu, LK_SMP_REJECTED);
        for (;;) __asm__ volatile("wfe");
    }
    /* A future main CPU must be able to use the same physical timebase.
     * An access fault here stays in this worker's fault mailbox; ownership
     * has not been released by the entry CPU yet.
     */
    (void)lk_cpu_ticks();
    cpu->sctlr = lk_cpu_enable_icache(level);
    lk_smp_entry_traces[slot].stage = 4;
    publish(cpu, LK_SMP_READY);
    while (!phase) __asm__ volatile("wfe" ::: "memory");
    barrier();
    cpu->checksum = checksum(cpu->target);
    lk_smp_entry_traces[slot].stage = 5;
    publish(cpu, LK_SMP_DONE);
    lk_smp_park_cpu((lk_u32)slot);
}

int lk_smp_start(const struct lk_smp_config *config, struct lk_smp_result *result)
{
    if (!result || started) return -1;
    *result = (struct lk_smp_result){0};
    if (!config || !config->count || config->count > LK_SMP_MAX_CPUS ||
        (config->conduit != LK_PSCI_SMC && config->conduit != LK_PSCI_HVC)) return -2;
    lk_u64 boot_mpidr, boot_midr, level, control;
    __asm__ volatile("mrs %0, mpidr_el1; mrs %1, midr_el1; mrs %2, CurrentEL" :
                     "=r"(boot_mpidr), "=r"(boot_midr), "=r"(level));
    level >>= 2;
    if (level != 1 && level != 2) return -2;
    lk_u32 primary = config->count;
    for (lk_u32 i = 0; i < config->count; ++i) {
        if (config->affinity[i] & ~LK_MPIDR_AFFINITY_MASK) return -2;
        for (lk_u32 j = 0; j < i; ++j)
            if (config->affinity[i] == config->affinity[j]) return -2;
        if (config->affinity[i] == (boot_mpidr & LK_MPIDR_AFFINITY_MASK)) primary = i;
    }
    lk_u32 frequency = lk_cpu_counter_frequency();
    if (primary == config->count || !frequency) return -2;
    if (level == 2) __asm__ volatile("mrs %0, sctlr_el2" : "=r"(control));
    else __asm__ volatile("mrs %0, sctlr_el1" : "=r"(control));
    if (control & 5) return -2;
    lk_u32 version = (lk_u32)lk_psci_call(config->conduit, PSCI_VERSION, 0, 0, 0);
    result->psci_version = version;
    if ((version & 0x80000000U) || version < 2) return -2;
    /* One-shot: no stack/mailbox reuse if a timed-out CPU arrives late. */
    started = 1;
    lk_smp_conduit = config->conduit;
    expected_el = (lk_u32)level;
    expected_frequency = frequency;
    result->requested = config->count;
    result->primary = primary;
    result->main = primary;
    for (lk_u32 i = 0; i < config->count; ++i) {
        lk_smp_cpus[i].target = config->affinity[i];
        lk_smp_entry_affinities[i] = config->affinity[i];
        *stack_guard(i) = STACK_GUARD ^ i;
        lk_smp_cpus[i].cpu_on = 0;
    }
    lk_smp_entry_primary = primary;
    barrier();
    lk_smp_entry_count = config->count;
    volatile struct lk_smp_cpu *boot = &lk_smp_cpus[primary];
    boot->mpidr = boot_mpidr; boot->midr = boot_midr; boot->exception_level = level;
    boot->sctlr = control;
    publish(boot, LK_SMP_READY);
    __asm__ volatile("dsb sy" ::: "memory");
    for (lk_u32 i = 0; i < config->count; ++i) {
        if (i == primary) continue;
        publish(&lk_smp_cpus[i], LK_SMP_REQUESTED);
        lk_smp_cpus[i].cpu_on = (int)(lk_u32)lk_psci_call(config->conduit, PSCI_CPU_ON64,
            config->affinity[i], (lk_uptr)lk_secondary_entry, i);
        if (lk_smp_cpus[i].cpu_on) {
            lk_debug_event("smp.cpu_on.target", config->affinity[i]);
            lk_debug_event("smp.cpu_on.status", (lk_u64)lk_smp_cpus[i].cpu_on);
        }
    }
    lk_u64 timeout = frequency / 2U + 1, start = lk_cpu_ticks();
    for (;;) {
        int pending = 0;
        for (lk_u32 i = 0; i < config->count; ++i)
            if (!lk_smp_cpus[i].cpu_on && state_of(&lk_smp_cpus[i]) == LK_SMP_REQUESTED) pending = 1;
        if (!pending || lk_cpu_ticks() - start >= timeout) break;
        __asm__ volatile("yield");
    }
    /* All acknowledged workers begin bounded computation at the same release. */
    barrier(); phase = 1;
    __asm__ volatile("dsb sy; sev" ::: "memory");
    boot->checksum = checksum(boot->target);
    publish(boot, LK_SMP_DONE);
    start = lk_cpu_ticks();
    for (;;) {
        int pending = 0;
        for (lk_u32 i = 0; i < config->count; ++i)
            if (!lk_smp_cpus[i].cpu_on && state_of(&lk_smp_cpus[i]) == LK_SMP_READY) pending = 1;
        if (!pending || lk_cpu_ticks() - start >= timeout) break;
        __asm__ volatile("yield");
    }
    for (lk_u32 i = 0; i < config->count; ++i) {
        volatile struct lk_smp_cpu *cpu = &lk_smp_cpus[i];
        lk_u32 state = state_of(cpu);
        if (cpu->cpu_on || (state != LK_SMP_READY && state != LK_SMP_DONE) ||
            !identity_valid(i, primary)) continue;
        ++result->online;
        result->online_mask |= 1U << i;
        if (state == LK_SMP_DONE && cpu->checksum == checksum(cpu->target)) {
            ++result->passed;
            result->passed_mask |= 1U << i;
        }
    }
    /* Select by actual, verified MIDR, never by an assumed logical CPU ID.
     * Keep the current CPU on a tie; unknown/unavailable parts fall back.
     */
    for (lk_u32 p = 0; p < 2 && config->main_parts[p]; ++p) {
        for (lk_u32 n = 0; n < config->count; ++n) {
            lk_u32 i = (primary + n) % config->count;
            lk_u64 midr = lk_smp_cpus[i].midr;
            if ((result->passed_mask & (1U << i)) && (midr >> 24 & 255) == 0x41 &&
                (midr >> 4 & 4095) == config->main_parts[p]) {
                result->main = i;
                goto selected;
            }
        }
    }
selected:
    return result->passed == config->count ? 0 : -1;
}

int lk_smp_handoff(const struct lk_smp_result *result, void (*continuation)(void))
{
    if (!started || !result || !continuation || !result->requested ||
        result->requested > LK_SMP_MAX_CPUS || result->primary >= result->requested ||
        result->main >= result->requested || lk_smp_main_target) return -1;
    lk_u64 mpidr;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    if ((mpidr & LK_MPIDR_AFFINITY_MASK) != lk_smp_cpus[result->primary].target) return -1;
    if (result->main == result->primary) return 0;
    if (!(result->passed_mask & (1U << result->main)) ||
        state_of(&lk_smp_cpus[result->main]) != LK_SMP_DONE ||
        !identity_valid(result->main, result->primary)) return -1;
    main_continuation = continuation;
    /* Leaf assembly publishes the target only after abandoning this stack. */
    lk_smp_release_main(result->main + 1);
}

int lk_smp_quiesced(void)
{
    if (!stopped || !lk_smp_entry_count || retired_main >= lk_smp_entry_count) return 0;
    lk_u64 mpidr;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    return (mpidr & LK_MPIDR_AFFINITY_MASK) == lk_smp_entry_affinities[retired_main] &&
        retired_mask == (((1U << lk_smp_entry_count) - 1) & ~(1U << retired_main));
}

int lk_smp_quiesce(const struct lk_smp_result *result)
{
    if (stopped) return lk_smp_quiesced() ? 0 : -1;
    if (!started || stop_started || !result || !result->requested ||
        result->requested > LK_SMP_MAX_CPUS || result->requested != lk_smp_entry_count ||
        result->primary != lk_smp_entry_primary || result->primary >= result->requested ||
        result->passed_mask != (1U << result->requested) - 1) return -1;
    lk_u64 mpidr;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    lk_u32 current = result->requested;
    for (lk_u32 i = 0; i < result->requested; ++i) {
        if (state_of(&lk_smp_cpus[i]) != LK_SMP_DONE || !identity_valid(i, result->primary)) return -1;
        if ((mpidr & LK_MPIDR_AFFINITY_MASK) == lk_smp_cpus[i].target) current = i;
    }
    if (current == result->requested) return -1;
    stop_started = 1;
    retired_main = current;
    for (lk_u32 i = 0; i < result->requested; ++i)
        if (i != current) lk_smp_stop_requests[i] = 1;
    __asm__ volatile("dsb sy; sev" ::: "memory");
    lk_u64 start = lk_cpu_ticks();
    lk_u32 wanted = ((1U << result->requested) - 1) & ~(1U << current);
    for (;;) {
        for (lk_u32 i = 0; i < result->requested; ++i) {
            if (i == current || (retired_mask & (1U << i))) continue;
            if (state_of(&lk_smp_cpus[i]) == LK_SMP_STOP_FAILED) return -1;
            lk_u64 state = lk_psci_call(lk_smp_conduit, PSCI_AFFINITY_INFO64,
                                        lk_smp_cpus[i].target, 0, 0);
            if (state == 1) retired_mask |= 1U << i; /* PSCI OFF, not our mailbox. */
            else if (state != 0 && state != 2) return -1;
        }
        if (retired_mask == wanted) { stopped = 1; return 0; }
        if (lk_cpu_ticks() - start >= expected_frequency) return -1;
        __asm__ volatile("yield" ::: "memory");
    }
}

void lk_smp_report(const struct lk_smp_result *result)
{
    for (lk_u32 i = 0; i < result->requested; ++i) {
        volatile struct lk_smp_cpu *cpu = &lk_smp_cpus[i];
        lk_u32 state = state_of(cpu);
        lk_puts("YukinoXNU: cpu"); lk_putdec(i); lk_puts(" ");
        if (result->online_mask & (1U << i)) {
            lk_puts(((cpu->midr >> 24) & 255) == 0x41 ? lk_cpu_arm_part((cpu->midr >> 4) & 4095) : "unknown CPU");
            lk_puts(" MPIDR="); lk_puthex(cpu->mpidr & LK_MPIDR_AFFINITY_MASK);
            lk_puts(" EL"); lk_putdec(cpu->exception_level);
            lk_puts(result->passed_mask & (1U << i) ?
                    " test=pass\n" : " test=FAIL\n");
        } else {
            lk_puts("CPU_ON="); lk_puthex((lk_u64)cpu->cpu_on);
            lk_puts(" state="); lk_putdec(state);
            lk_puts(" entry="); lk_putdec(lk_smp_entry_traces[i].stage);
            lk_puts(" target="); lk_puthex(cpu->target);
            if (state == LK_SMP_FAULT) { lk_puts(" ESR="); lk_puthex(cpu->esr); }
            lk_puts("\n");
        }
        if (i != result->primary && !(result->passed_mask & (1U << i))) {
            lk_debug_event("smp.entry.context", lk_smp_entry_traces[i].context);
            lk_debug_event("smp.entry.mpidr", lk_smp_entry_traces[i].mpidr);
            lk_debug_event("smp.entry.el", lk_smp_entry_traces[i].exception_level);
            lk_debug_event("smp.entry.sctlr", lk_smp_entry_traces[i].sctlr);
        }
    }
    lk_puts("YukinoXNU: SMP online="); lk_putdec(result->online); lk_puts("/"); lk_putdec(result->requested);
    lk_puts(" selftest="); lk_putdec(result->passed); lk_puts("/"); lk_putdec(result->requested); lk_puts("\n");
}

void lk_smp_boot(lk_u32 hardware_pes, struct lk_smp_result *result)
{
    *result = (struct lk_smp_result){0};
    struct lk_smp_config config = {0};
    if (lk_platform_smp_config(hardware_pes, &config)) {
        lk_puts("YukinoXNU: SMP unavailable (no verified topology)\n");
        return;
    }
    lk_puts("YukinoXNU: starting SMP via PSCI\n");
    int status = lk_smp_start(&config, result);
    if (!result->requested) {
        lk_puts("YukinoXNU: SMP refused status="); lk_puthex((lk_u64)status);
        lk_puts(" PSCI="); lk_puthex(result->psci_version); lk_puts("\n");
    }
}
