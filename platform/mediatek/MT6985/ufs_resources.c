#include <platform/ufs.h>
#include <lk/fdt.h>

int mt6985_ufs_resources(const struct lk_fdt *tree, struct lk_memory_range *range)
{
    if (!range) return -1;
    *range=(struct lk_memory_range){0};
    struct lk_memory_range reg;
    struct lk_fdt_resource_request request={.compatible="mediatek,mt8183-ufshci",
        .first_address=0x112b0000,.ranges=&reg,.capacity=1};
    if (!tree || lk_fdt_identity_bus_resources(tree,"soc",&request) ||
        request.count!=1 || reg.base!=0x112b0000 || reg.size!=0x2300) return -1;
    *range=reg;
    return 0;
}
