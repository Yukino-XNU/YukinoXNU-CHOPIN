#pragma once
#include <lk/fdt.h>
#define LK_GIC_HW_MAX_FRAMES 16u
struct lk_gic_runtime;
struct lk_gic_hw {
    lk_u64 mpidr, mpidr_affinity, matched_affinity, matched_offset;
    lk_u32 pidr2, gicd_typer, version, frames, stride, last, vlpis;
    lk_u32 matched, gicr_typer_lo[LK_GIC_HW_MAX_FRAMES], gicr_affinity[LK_GIC_HW_MAX_FRAMES];
    lk_u64 gicr_offset[LK_GIC_HW_MAX_FRAMES];
    lk_u32 gicr_stride[LK_GIC_HW_MAX_FRAMES];
};
typedef int (*lk_gic_hw_reader)(void *ctx, lk_u64 addr, lk_u32 *v);
int lk_gic_hw_probe(const struct lk_fdt *tree, lk_gic_hw_reader reader, void *ctx,
                    lk_u64 mpidr, struct lk_gic_hw *out);
lk_u64 lk_gic_mpidr_affinity(lk_u64 mpidr);

int lk_gic_hw_scan(const struct lk_gic_runtime *, lk_gic_hw_reader, void *, lk_u64, struct lk_gic_hw *);

/* Shared diagnostic path: hardware is reached only after a successful
 * verified event. The device adapter supplies the real MRS/LDR callbacks. */
typedef int (*lk_gic_hw_emitter)(void *, unsigned char, lk_u64, lk_u64, lk_u64, lk_u64);
typedef int (*lk_gic_hw_mpidr_reader)(void *, lk_u64 *);
struct lk_gic_hw_io {
    lk_gic_hw_reader read32;
    lk_gic_hw_mpidr_reader read_mpidr;
    lk_gic_hw_emitter emit;
    void *context;
};
int lk_gic_hw_diagnose(const struct lk_fdt *, const struct lk_gic_hw_io *, struct lk_gic_hw *);
