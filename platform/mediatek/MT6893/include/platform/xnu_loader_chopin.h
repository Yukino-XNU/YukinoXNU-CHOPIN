#pragma once
#include <lk/xnu.h>
#include <lk/memory_map.h>
struct lk_chopin_xnu_plan {
    lk_u64 kernel_base, load_size, page_size;
    lk_u64 args, adt, stack_top;
    lk_u64 gicd, gicr;
    lk_u32 cpus;
};
int lk_chopin_xnu_plan_build(struct lk_memory_map *map, const struct lk_xnu_image *image,
                             lk_u64 physical_base, const struct lk_fdt *tree,
                             struct lk_chopin_xnu_plan *plan);
int lk_chopin_xnu_plan_validate(const struct lk_chopin_xnu_plan *plan);
