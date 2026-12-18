#pragma once
#include <lk/types.h>

enum lk_hw_cpu_kind { LK_HW_CPU_NONE, LK_HW_CPU_DSU110 };
enum lk_hw_dram_kind { LK_HW_DRAM_NONE, LK_HW_DRAM_MTK_EMI_V2 };
#define LK_HW_MAX_EMI_CONTROLLERS 2
#define LK_HW_MAX_EMI_CHANNELS 4
struct lk_emi_layout {
    lk_u64 central, channels[LK_HW_MAX_EMI_CHANNELS];
};
struct lk_hardware_layout {
    enum lk_hw_cpu_kind cpu_kind;
    enum lk_hw_dram_kind dram_kind;
    lk_u32 emi_count;
    struct lk_emi_layout emi[LK_HW_MAX_EMI_CONTROLLERS];
};
struct lk_hardware_io {
    int (*read32)(lk_u64 address, lk_u32 *value, void *context);
    int (*read_dsu)(lk_u64 *value, void *context);
    void *context;
};
struct lk_dram_info { lk_u64 bytes; lk_u32 controllers, channels, ranks; };
struct lk_hardware_info {
    lk_u32 cores, pes;
    struct lk_dram_info dram;
    int cpu_status, dram_status;
};
/* Platform supplies only layout/backend selection, never inventory values. */
void lk_platform_hardware_layout(struct lk_hardware_layout *layout);
void lk_hardware_detect(const struct lk_hardware_layout *layout,
                         const struct lk_hardware_io *io, struct lk_hardware_info *info);
void lk_hardware_probe(struct lk_hardware_info *info);
/* Shared MediaTek EMI v2 decoder. Reads hardware twice for a stable snapshot;
 * no FDT, rank-size handoff data or destructive memory probes are used.
 */
int lk_emi_v2_capacity(const struct lk_hardware_layout *layout,
                       const struct lk_hardware_io *io, struct lk_dram_info *dram);
