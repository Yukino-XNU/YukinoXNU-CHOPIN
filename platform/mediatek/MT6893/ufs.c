#include <platform/ufs.h>
#include <lk/ufs.h>
#include <lk/ufshci.h>
#include <lk/memory.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static lk_u32 rd(const struct lk_dma_io *io, lk_u32 r)
{
    return io->read32(io->context, r);
}

int mt6893_ufs_legacy_mode(const struct lk_dma_io *io, lk_u32 *mode)
{
    if (!io || !io->read32 || !mode) return LK_BLOCK_INVALID;
    *mode = rd(io, 0x28);
    return *mode == 0xffffffffU || (*mode & 1U) ? LK_BLOCK_UNSUPPORTED : 0;
}

int mt6893_ufs_prepare(const struct lk_dma_io *io, struct lk_ufs_link_state *s, int mode)
{
    if (!s) return LK_BLOCK_INVALID;
    memset(s, 0, sizeof(*s));
    s->stage = 1;
    if (!io || !io->read32 || !io->write32 || !io->time_us)
        return LK_BLOCK_INVALID;
    if (mode < LK_UFS_INHERITED || mode > LK_UFS_COLD)
        return LK_BLOCK_INVALID;

    lk_u32 queue = 0;
    int error = mt6893_ufs_legacy_mode(io, &queue);
    if (error) return error;

    lk_ufs_snapshot(io, &s->before);
    if (s->before.enable == 0xffffffffU || s->before.cap == 0xffffffffU)
        return LK_BLOCK_IO;
    if (s->before.doorbell || s->before.task_doorbell)
        return LK_BLOCK_BUSY;

    /* Milestone E Step 1 (read-only): only take over an already enabled,
     * link-up, idle UFSHCI inherited from stock LK.  Never touch unverified
     * MT6893 clock/reset/SMC registers when HCE=0 or during recovery. */
    if (mode == LK_UFS_RECOVER || !(s->before.enable & 1U) ||
        (s->before.status & 3U) != 3U || (s->before.status & 0x30U))
        return LK_BLOCK_UNSUPPORTED;

    s->ip_version = s->before.version;
    s->stage = 6;
    s->restarted = 0;
    return 0;
}

int mt6893_ufs_power(const struct lk_dma_io *io, struct lk_ufs_power_state *s, unsigned limit)
{
    (void)io;
    if (!s || !limit || limit > 5) return LK_BLOCK_INVALID;
    memset(s, 0, sizeof(*s));
    s->stage = 1;
    return LK_BLOCK_UNSUPPORTED;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
