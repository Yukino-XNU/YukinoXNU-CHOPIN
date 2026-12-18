#include <platform/display.h>

int mt6985_display_resources(const struct lk_fdt *tree, struct mt6985_display_resources *resources)
{
    if (!tree || !resources) return -1;
    struct mt6985_display_resources result = {0};
    struct lk_memory_range banks[4][4];
    struct lk_fdt_resource_request query[] = {
        {.compatible = "mediatek,mt6985-disp-ovl", .first_address = 0x14402000, .ranges = banks[0], .capacity = 4},
        {.compatible = "mediatek,mt6985-dsi", .first_address = 0x1400d000, .ranges = banks[1], .capacity = 4},
        {.compatible = "mediatek,mt6985-disp-mutex", .first_address = 0x14001000, .ranges = banks[2], .capacity = 4},
        {.compatible = "mediatek,mt6985-disp-ovl", .first_address = 0x14602000, .ranges = banks[3], .capacity = 4},
    };
    if (lk_fdt_root_resources_many(tree, query, 4)) return -1;
    for (lk_u32 i = 0; i < 3; ++i) if (query[i].status) return query[i].status;
    if (query[0].count != 1 || banks[0][0].size != 0x1000 ||
        query[1].count != 1 || banks[1][0].size != 0x1000 || query[2].count != 4) return -1;
    result.ovl = banks[0][0]; result.dsi = banks[1][0];
    const lk_u64 expected[] = {0x14001000, 0x14201000, 0x14401000, 0x14601000};
    for (lk_u32 i = 0; i < 4; ++i)
        if (banks[2][i].base != expected[i] || banks[2][i].size != 0x1000) return -1;
    result.mutex = banks[2][0]; result.side_mutex = banks[2][1];
    result.ovl_mutex = banks[2][2]; result.side_ovl_mutex = banks[2][3];
    if (query[3].status && query[3].status != -2) return query[3].status;
    if (!query[3].status) {
        if (query[3].count != 1 || banks[3][0].size != 0x1000) return -1;
        result.side_ovl = banks[3][0];
    }
    *resources = result;
    return 0;
}

