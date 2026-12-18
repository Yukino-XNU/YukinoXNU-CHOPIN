#include <lk/hardware.h>
#include <lk/cpu.h>
#include <lk/probe.h>
#include <lk/log.h>

void lk_hardware_detect(const struct lk_hardware_layout *layout,
                         const struct lk_hardware_io *io, struct lk_hardware_info *info)
{
    if (!info) return;
    *info = (struct lk_hardware_info){.cpu_status = -2, .dram_status = -2};
    if (!layout || !io) return;
    if (layout->cpu_kind == LK_HW_CPU_DSU110 && io->read_dsu) {
        lk_u64 config;
        info->cpu_status = io->read_dsu(&config, io->context);
        if (!info->cpu_status)
            info->cpu_status = lk_cpu_dsu110_decode(config, &info->cores, &info->pes);
    }
    if (layout->dram_kind == LK_HW_DRAM_MTK_EMI_V2)
        info->dram_status = lk_emi_v2_capacity(layout, io, &info->dram);
}

static int read32(lk_u64 address, lk_u32 *value, void *context)
{
    (void)context;
    int status = lk_probe_read32((const volatile lk_u32 *)(lk_uptr)address, value);
    if (status) lk_debug_event("hardware.read32.fault", address);
    return status;
}

static int read_dsu(lk_u64 *value, void *context)
{
    (void)context;
    int status = lk_probe_dsu110(value);
    if (status) lk_debug_event("hardware.dsu.status", (lk_u64)status);
    return status;
}

void lk_hardware_probe(struct lk_hardware_info *info)
{
    struct lk_hardware_layout layout = {0};
    lk_platform_hardware_layout(&layout);
    /* Assign callbacks at runtime: an aggregate initializer can emit absolute
     * function pointers in LLVM's constant data, invalid for a relocated Image.
     */
    struct lk_hardware_io io;
    io.read32 = read32;
    io.read_dsu = read_dsu;
    io.context = 0;
    lk_hardware_detect(&layout, &io, info);
}
