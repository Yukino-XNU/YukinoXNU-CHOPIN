#pragma once
#include <lk/memory_map.h>

/* Redistributor lookup includes Aff3 and the optional GICv4 VLPI frames. */
int lk_gicr_find(const volatile void *mapping, lk_u64 size, lk_u64 mpidr, lk_u64 *offset);
typedef int (*lk_gic_reader)(const volatile lk_u32 *, lk_u32 *);
int lk_gicr_lookup(const volatile void *mapping, lk_u64 size, lk_u64 mpidr,
                    lk_gic_reader reader, lk_u64 *offset);
/* Permanent EL1 Group1 virtual-timer/SGI setup, IRQ masked. Mapped MMIO windows;
 * does not enable the timer or unmask DAIF. Returns a nonzero failure stage.
 * After failure, the kernel caller must halt rather than use partial setup. */
int lk_gic_group1_init(struct lk_memory_range distributor,
                        struct lk_memory_range redistributors, lk_u32 timer_irq, lk_u32 ipi_sgi);
struct lk_gic_test {
    lk_u64 redistributor, elapsed_us;
    lk_u32 stage, intid, distributor, frequency;
    /* Stage 5: group/priority, trigger, EOI, PMR, PPI ownership, group enable. */
    lk_u32 detail, group, priority, config, enabled, pmr;
};
/* Opt-in EL1 diagnostic, one virtual timer IRQ through non-secure Group 1.
 * Refuses an active timer/PPI or legacy routing. Restores modified state on
 * success and bounded failures. A firmware trap/abort still halts via pstore. */
int lk_gic_timer_test(struct lk_memory_range distributor, struct lk_memory_range redistributors,
                      lk_u32 virtual_timer_irq, struct lk_gic_test *result);
