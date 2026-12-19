#pragma once
#include <lk/xnu.h>
#include <lk/fdt.h>
struct lk_m23_layout {
    lk_u64 page_size;
    lk_u64 usable_base, usable_size;
    lk_u64 gicd, gicr;
    lk_u32 cpus;
};
int lk_m23_xnu_validate_layout(const struct lk_m23_layout *l);
int lk_m23_xnu_chopin_profile(struct lk_xnu_profile *p);
int lk_m23_xnu_chopin_info(const struct lk_fdt *tree, struct lk_m23_layout *out);
int lk_platform_wdt_handoff(const struct lk_fdt *tree);
void lk_platform_smp_bind_fdt(const struct lk_fdt *tree);
int lk_chopin_emi_ranges(struct lk_memory_range out[2]);
int lk_chopin_scp_range(struct lk_memory_range *out);
