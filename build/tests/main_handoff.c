#include <lk/hardware.h>
#include <lk/smp.h>
#include <lk/log.h>
#include "fill_cases.h"

/* Linked only into the integration fixture. QEMU's homogeneous A57 CPUs
 * cannot model MT6985's heterogeneous MIDRs: supply virtual topology and
 * explicitly select CPU1, while keeping the real SMP and handoff code.
 */
void __wrap_lk_hardware_probe(struct lk_hardware_info *info)
{
    if (bulk_fill_cases()) {
        lk_puts("YukinoXNU: bulk fill selftest FAILED\n");
        for (;;) __asm__ volatile("wfe");
    }
    lk_puts("YukinoXNU: bulk fill bounds passed\n");
    *info = (struct lk_hardware_info){.cores = 8, .pes = 8, .dram_status = -2};
}

int __wrap_lk_platform_smp_config(lk_u32 hardware_pes, struct lk_smp_config *config)
{
    (void)hardware_pes;
    lk_u64 level;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(level));
    *config = (struct lk_smp_config){.count = 8,
        .conduit = level == 8 ? LK_PSCI_SMC : LK_PSCI_HVC};
    for (lk_u32 i = 0; i < 8; ++i) config->affinity[i] = i;
    return 0;
}

int __real_lk_smp_handoff(const struct lk_smp_result *, void (*)(void));
int __wrap_lk_smp_handoff(const struct lk_smp_result *result, void (*continuation)(void))
{
    struct lk_smp_result selected = *result;
    selected.main = 1;
    /* The real handoff consumes this copy before relinquishing the stack. */
    return __real_lk_smp_handoff(&selected, continuation);
}
