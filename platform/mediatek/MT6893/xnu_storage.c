#include <lk/xnu_storage.h>
#include <platform/ufs.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

int lk_xnu_platform_ufs_resource(const char *compatible, lk_u64 address, lk_u64 size)
{
    const char expected[] = "mediatek,mt6893-ufshci";
    if (!compatible || address != MT6893_UFSHCI_BASE || size != MT6893_UFSHCI_SIZE)
        return LK_BLOCK_UNSUPPORTED;
    for (unsigned i = 0; i < sizeof(expected); ++i)
        if (compatible[i] != expected[i]) return LK_BLOCK_UNSUPPORTED;
    return 0;
}

int lk_xnu_platform_ufs(const char *compatible, lk_u64 address, lk_u64 size,
                        const struct lk_dma_io *io, lk_u32 *mode)
{
    int error = lk_xnu_platform_ufs_resource(compatible, address, size);
    return error ? error : mt6893_ufs_legacy_mode(io, mode);
}

int lk_xnu_platform_ufs_prepare(const struct lk_dma_io *io, lk_u64 (*map)(lk_u64, lk_u64),
                                 struct lk_ufs_link_state *state, int recover)
{
    (void)map;
    return mt6893_ufs_prepare(io, state, recover);
}

int lk_xnu_platform_ufs_power(const struct lk_dma_io *io, struct lk_ufs_power_state *state, unsigned gear)
{
    return mt6893_ufs_power(io, state, gear);
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
