/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <lk/pcie.h>
struct mt6985_pcie_banks {
    struct lk_pcie_io spm,vlp,clocks,rc,sif,ckm,mac;
};
struct mt6985_pcie_state {unsigned stage;lk_u32 phy,mac,protect,link,ltssm;};
/* Exclusive PCIe0 bootstrap owner; no PCIe1 reset, no MSI/DMA enable.
 * Board must provide validated mappings and a powered, released endpoint. */
int mt6985_pcie_start(const struct mt6985_pcie_banks *,struct mt6985_pcie_state *);
