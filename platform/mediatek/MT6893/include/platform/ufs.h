#pragma once
#include <lk/block.h>
#include <lk/memory_map.h>
#include <lk/ufs.h>

struct lk_fdt;

#define MT6893_UFSHCI_BASE 0x11270000ULL
#define MT6893_UFSHCI_SIZE 0x2300ULL

int mt6893_ufs_resources(const struct lk_fdt *tree, struct lk_memory_range *range);
int mt6893_ufs_legacy_mode(const struct lk_dma_io *io, lk_u32 *mode);
int mt6893_ufs_prepare(const struct lk_dma_io *io, struct lk_ufs_link_state *s, int mode);
int mt6893_ufs_power(const struct lk_dma_io *io, struct lk_ufs_power_state *s, unsigned limit);
