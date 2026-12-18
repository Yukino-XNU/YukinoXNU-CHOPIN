/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <lk/types.h>
/* One serialized owner covers CFG selector and data accesses. Platform must
 * establish power/clocks and disable interrupts before handing over a root. */
struct lk_pcie_io {
    void *context;
    lk_u32 (*read32)(void *,unsigned);
    void (*write32)(void *,unsigned,lk_u32);
    lk_u64 (*time_us)(void *);
    void (*delay_us)(void *,unsigned);
};
struct lk_pcie_endpoint {
    unsigned stage,vendor,device,class_code;
    lk_u32 bar_original,bar_high,command,bar_address,bar_size;
};
int lk_mtk_pcie_cfg_read(const struct lk_pcie_io *,unsigned,unsigned,unsigned,unsigned,lk_u32 *);
int lk_mtk_pcie_cfg_write(const struct lk_pcie_io *,unsigned,unsigned,unsigned,unsigned,lk_u32);
/* Read real bus1/device0 identity and assign only a bounded memory BAR.
 * Never enable bus mastering; an already DMA-active endpoint is refused.
 * Only MediaTek network-class endpoints are eligible for a BAR assignment. */
int lk_mtk_pcie_endpoint(const struct lk_pcie_io *,lk_u32,lk_u32,struct lk_pcie_endpoint *);

/* Serialized firmware owner: mask MSI/MSI-X/INTx before DMA, verify both
 * root and endpoint command bits, and revoke endpoint first when stopping. */
int lk_mtk_pcie_bus_master(const struct lk_pcie_io *,int);
