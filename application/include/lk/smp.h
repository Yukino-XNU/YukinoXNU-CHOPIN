#pragma once
#define LK_SMP_MAX_CPUS 16
#define LK_SMP_STACK_SHIFT 12
#define LK_SMP_TRACE_SHIFT 6
#define LK_SMP_STATE_OFFSET 80
#define LK_SMP_CPU_OFF_OFFSET 88
#define LK_SMP_STOPPING_VALUE 6
#define LK_SMP_STOP_FAILED_VALUE 7
#ifndef __ASSEMBLER__
#include <lk/types.h>

#define LK_MPIDR_AFFINITY_MASK 0xff00ffffffULL
enum lk_psci_conduit { LK_PSCI_NONE, LK_PSCI_SMC, LK_PSCI_HVC };
enum lk_smp_state { LK_SMP_OFF, LK_SMP_REQUESTED, LK_SMP_READY, LK_SMP_DONE, LK_SMP_FAULT, LK_SMP_REJECTED,
                    LK_SMP_STOPPING = LK_SMP_STOPPING_VALUE, LK_SMP_STOP_FAILED = LK_SMP_STOP_FAILED_VALUE };
struct lk_smp_config {
    enum lk_psci_conduit conduit;
    lk_u32 count;
    lk_u64 affinity[LK_SMP_MAX_CPUS];
    /* Optional ARM MIDR part preferences, strongest first; zero disables. */
    lk_u32 main_parts[2];
};
struct lk_smp_cpu {
    lk_u64 target, mpidr, midr, exception_level, sctlr, stack_pointer;
    lk_u64 checksum, esr, elr, far;
    lk_u32 state;
    int cpu_on;
    int cpu_off;
} __attribute__((aligned(128)));
_Static_assert(sizeof(struct lk_smp_cpu) == 128, "ASM mailbox stride");
_Static_assert(__builtin_offsetof(struct lk_smp_cpu, state) == LK_SMP_STATE_OFFSET, "ASM state offset");
_Static_assert(__builtin_offsetof(struct lk_smp_cpu, cpu_off) == LK_SMP_CPU_OFF_OFFSET, "ASM CPU_OFF offset");
struct lk_smp_result {
    lk_u32 requested, online, passed, primary, psci_version;
    /* Verified once after the handshake, shared by summary and report. */
    lk_u32 online_mask, passed_mask;
    lk_u32 main;
};
struct lk_smp_entry_trace {
    lk_u64 stage, mpidr, context, exception_level, sctlr, stack_pointer, reserved[2];
};
_Static_assert(sizeof(struct lk_smp_entry_trace) == (1U << LK_SMP_TRACE_SHIFT), "ASM trace stride");
_Static_assert(__builtin_offsetof(struct lk_smp_entry_trace, stack_pointer) == 40, "ASM trace layout");
extern volatile lk_u64 lk_smp_entry_affinities[LK_SMP_MAX_CPUS] __attribute__((visibility("hidden")));
extern volatile lk_u32 lk_smp_entry_count __attribute__((visibility("hidden")));
extern volatile lk_u32 lk_smp_entry_primary __attribute__((visibility("hidden")));
extern volatile struct lk_smp_entry_trace lk_smp_entry_traces[LK_SMP_MAX_CPUS]
    __attribute__((visibility("hidden")));
/* SoC topology addresses/conduit only. Count comes from hardware inventory. */
int lk_platform_smp_config(lk_u32 hardware_pes, struct lk_smp_config *config);
int lk_smp_start(const struct lk_smp_config *config, struct lk_smp_result *result);
void lk_smp_report(const struct lk_smp_result *result);
void lk_smp_boot(lk_u32 hardware_pes, struct lk_smp_result *result);
/* One-way transfer from the entry CPU to a verified worker. The continuation
 * must never return or reference entry-CPU locals: its stack is reclaimed.
 * Returns 0 if already on the selected CPU, -1 if refused. A transfer never
 * returns: the entry CPU parks without touching its old stack or the log.
 */
int lk_smp_handoff(const struct lk_smp_result *result, void (*continuation)(void));
/* One-way preparation before the boot menu. Every known CPU must have passed
 * the handshake. Confirm actual PSCI AFFINITY_INFO OFF for every other CPU,
 * including the original entry CPU whose stack was reclaimed. Failure leaves
 * lk running, but may already have powered off some workers; never retry boot.
 */
int lk_smp_quiesce(const struct lk_smp_result *result);
int lk_smp_quiesced(void);
lk_u64 lk_psci_call(lk_u64 conduit, lk_u64 function, lk_u64 argument0,
                    lk_u64 argument1, lk_u64 argument2);
extern volatile struct lk_smp_cpu lk_smp_cpus[LK_SMP_MAX_CPUS]
    __attribute__((visibility("hidden")));
extern unsigned char lk_secondary_stacks[] __attribute__((visibility("hidden")));
void lk_secondary_entry(void) __attribute__((visibility("hidden")));
#endif
