#include <lk/xnu_abi.h>
#include <platform/xnu_loader_chopin.h>
#include <platform/gic_runtime.h>
int lk_chopin_xnu_plan_validate(const struct lk_chopin_xnu_plan *p)
{
    if (!p || p->page_size != LK_XNU_PAGE_SIZE || !p->kernel_base || !p->load_size ||
        !p->args || !p->adt || !p->stack_top || !p->gicd || !p->gicr || !p->cpus) return -1;
    if (p->kernel_base & (p->page_size - 1u)) return -2;
    if (p->kernel_base + p->load_size < p->kernel_base) return -3;
    if (p->stack_top < p->kernel_base + p->load_size) return -4;
    return 0;
}
int lk_chopin_xnu_plan_build(struct lk_memory_map *map, const struct lk_xnu_image *image,
                             lk_u64 physical_base, const struct lk_fdt *tree,
                             struct lk_chopin_xnu_plan *plan)
{
    if (!map || !image || !tree || !plan) return -1;
    struct lk_gic_runtime g;
    if (lk_gic_runtime_parse(tree, &g)) return -2;
    *plan = (struct lk_chopin_xnu_plan){0};
    plan->page_size = LK_XNU_PAGE_SIZE;
    plan->kernel_base = physical_base;
    plan->load_size = image->size;
    plan->args = physical_base + LK_XNU_ADT_OFFSET;
    plan->adt = plan->args + LK_XNU_ADT_OFFSET;
    plan->stack_top = physical_base + LK_XNU_METADATA_SIZE;
    plan->gicd = g.distributor.base;
    plan->gicr = g.redistributors.base;
    plan->cpus = g.cpus;
    return lk_chopin_xnu_plan_validate(plan);
}
