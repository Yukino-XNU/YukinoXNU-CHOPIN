#pragma once
#include <lk/fdt.h>
#include <lk/memory_map.h>

#define CHOPIN_GICD_BASE 0x0C000000ull
#define CHOPIN_GICR_BASE 0x0C040000ull
#define CHOPIN_GICD_SIZE 0x40000u
#define CHOPIN_GICR_SIZE 0x200000u
#define CHOPIN_MAX_CPUS 8u

struct lk_gic_runtime {
    struct lk_memory_range distributor, redistributors;
    lk_u32 cpus;
    lk_u64 mpidr[CHOPIN_MAX_CPUS];
    lk_u32 cpu_reg[CHOPIN_MAX_CPUS];
    lk_u32 version;      /* from compatible: 3 */
    lk_u32 gicr_stride;  /* architectural minimum or explicit FDT stride */
    lk_u32 gicr_stride_explicit;
};
int lk_gic_runtime_parse(const struct lk_fdt *tree, struct lk_gic_runtime *out);
int lk_gic_runtime_validate(const struct lk_gic_runtime *in);
lk_u64 lk_gic_runtime_mpidr_from_reg(lk_u32 reg);
