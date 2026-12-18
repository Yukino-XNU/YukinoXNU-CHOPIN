#include <platform/ufs.h>
#include <lk/fdt.h>

int mt6893_ufs_resources(const struct lk_fdt *tree, struct lk_memory_range *range)
{
    if (!range) return -1;
    *range = (struct lk_memory_range){0};
    if (!tree) return -1;

    struct lk_memory_range reg = {0};
    lk_u32 count = 0;
    if (!lk_fdt_root_resources(tree, "mediatek,ufshci", MT6893_UFSHCI_BASE, &reg, 1, &count) &&
        count == 1 && reg.base == MT6893_UFSHCI_BASE && reg.size == MT6893_UFSHCI_SIZE) {
        *range = reg;
        return 0;
    }

    struct lk_fdt_resource_request request = {
        .compatible = "mediatek,ufshci",
        .first_address = MT6893_UFSHCI_BASE,
        .ranges = &reg,
        .capacity = 1,
    };
    if (!lk_fdt_identity_bus_resources(tree, "soc", &request) &&
        request.count == 1 && reg.base == MT6893_UFSHCI_BASE && reg.size == MT6893_UFSHCI_SIZE) {
        *range = reg;
        return 0;
    }
    return -1;
}
