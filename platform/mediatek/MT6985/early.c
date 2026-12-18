#include <lk/platform.h>
#include <lk/hardware.h>
#include <lk/smp.h>
#include <lk/xnu.h>
#include <platform/bootinfo.h>
#include <platform/xnu.h>
#ifdef LK_DIAGNOSTIC_WATCHDOG
#include <platform/watchdog.h>
#include <lk/log.h>
#endif

void lk_platform_puts(const char *text)
{
    /* UART/framebuffer addresses and handoff state still require board evidence. */
    (void)text;
}

void lk_platform_xnu_profile(struct lk_xnu_profile *profile)
{
    profile->model = "YukinoXNU MT6985";
    profile->compatible = "mediatek,mt6985";
    profile->resources = mt6985_xnu_resources;
#ifdef LK_XNU_BOOTSTRAP
    profile->single_cpu = 0;
    profile->psci_method = LK_PSCI_SMC;
    profile->sparse_memory = 1;
    profile->describe = mt6985_xnu_describe;
    profile->trace_io = mt6985_xnu_trace_io;
    profile->unavailable = 0; /* Native PSCI SMP and GIC timers. */
#else
    profile->unavailable = "MT6985 XNU: select the native bring-up build";
#endif
}

int lk_platform_reserved(const struct lk_fdt *tree, struct lk_memory_range *ranges,
                          lk_u32 capacity, lk_u32 *count)
{
    if (!ranges || !capacity || !count) return -1;
    *count = 0;
    struct mt6985_boot_framebuffer info;
    int status = mt6985_boot_framebuffer(tree, &info);
    if (status) return status;
    ranges[0] = (struct lk_memory_range){info.base, info.size};
    *count = 1;
    return 0;
}

#ifdef LK_DIAGNOSTIC_WATCHDOG
void lk_platform_watchdog_diagnostic(const struct lk_fdt *tree)
{
    struct lk_memory_range resource;
    if (mt6985_watchdog_resource(tree, &resource)) {
        lk_puts("YukinoXNU: AP watchdog resource refused\n");
        return;
    }
    /* Persist the attempt before touching MMIO so an access fault is visible. */
    lk_debug_event("watchdog.probe", resource.base);
    lk_u32 before = 0, after = 0;
    int status = mt6985_watchdog_stop((volatile void *)(lk_uptr)resource.base,
                                     resource.size, &before, &after);
    lk_debug_event("watchdog.before", before);
    lk_debug_event("watchdog.after", after);
    if (status) lk_puts("YukinoXNU: AP watchdog stop not confirmed\n");
}
#endif

void lk_platform_hardware_layout(struct lk_hardware_layout *layout)
{
    /* MT6985 register map. Values are sampled by shared application code;
     * neither corot's FDT CPU list nor its RAM/rank-size properties are used.
     */
    *layout = (struct lk_hardware_layout){
        .cpu_kind = LK_HW_CPU_DSU110,
        .dram_kind = LK_HW_DRAM_MTK_EMI_V2,
        /* Two physical EMIs, each with its own channel-enable field. These
         * are distinct controllers, not two aliases of one register bank.
         */
        .emi_count = 2,
        .emi = {
            {.central = 0x10219000, .channels = {0x10235000, 0x10245000}},
            {.central = 0x1021d000, .channels = {0x10255000, 0x10265000}},
        },
    };
}

int lk_platform_smp_config(lk_u32 hardware_pes, struct lk_smp_config *config)
{
    if (!hardware_pes || hardware_pes > 8) return -1;
    *config = (struct lk_smp_config){.conduit = LK_PSCI_SMC, .count = hardware_pes,
                                    .main_parts = {0xd4e, 0xd4d}}; /* X3, then A715. */
    /* Single DSU, one PE per core: MT6985 places core IDs in MPIDR.Aff1.
     * This is the processor address map; CPU inventory still comes from DSU.
     */
    for (lk_u32 i = 0; i < hardware_pes; ++i) config->affinity[i] = (lk_u64)i << 8;
    return 0;
}
