#pragma once
#include <lk/block.h>
/* SoC-specific admissibility of an inherited UFS controller; no writes. */
int lk_xnu_platform_ufs(const char *, lk_u64, lk_u64, const struct lk_dma_io *, lk_u32 *);
int lk_xnu_platform_ufs_resource(const char *, lk_u64, lk_u64);

#include <lk/ufs.h>
/* The native adapter supplies mapping; platform code owns all SoC addresses. */
int lk_xnu_platform_ufs_prepare(const struct lk_dma_io *,lk_u64 (*)(lk_u64,lk_u64),
                                 struct lk_ufs_link_state *,int recover);
int lk_xnu_platform_ufs_power(const struct lk_dma_io *,struct lk_ufs_power_state *,unsigned);

/* Read-only named GPT view on the already initialized root UFS LUN. Calls use
 * the native storage sleep mutex, sharing the existing serialized DMA owner. */
struct lk_native_partition {lk_u64 first,count,bytes;unsigned block_size;};
int yukino_storage_partition_open(const char *,struct lk_native_partition *);
int yukino_storage_partition_read(void *,lk_u64,unsigned,void *);
