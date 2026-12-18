#include <lk/hardware.h>

/* Shared EMI v2 register interpretation, independently implemented from the
 * field definitions in MiCode corot's drivers/memory/mediatek/emi-cen.c
 * (mt6877_compat, a2d_s6s_v2). Per-channel CONA is at offset zero.
 * Explicit rank size is ((extension << 4) | nibble) * 256 MiB.
 */
static int rank_bytes(lk_u32 cona, lk_u32 rank, lk_u64 *bytes)
{
    lk_u32 size = ((cona >> (16 + rank * 4)) & 15) | (((cona >> (8 + rank)) & 1) << 4);
    if (size) { *bytes = (lk_u64)size << 28; return 0; }
    lk_u32 row = 13 + ((cona >> (12 + rank * 2)) & 3) + (((cona >> (2 + rank)) & 1) * 4);
    lk_u32 col = 9 + ((cona >> (4 + rank * 2)) & 3);
    lk_u32 bank = (cona & (1U << (10 + rank))) ? 4 : (cona & (1U << 24)) ? 2 : 3;
    lk_u32 exponent = row + col + bank + 1 + ((cona >> 1) & 1);
    if (exponent >= 40) return -1;
    *bytes = 1ULL << exponent;
    return 0;
}

/* Keep one snapshot across all controllers. Every physical register must be
 * unique: aliases or duplicate controller/channel maps cannot inflate RAM.
 */
#define EMI_SNAPSHOT_MAX (LK_HW_MAX_EMI_CONTROLLERS * (1 + LK_HW_MAX_EMI_CHANNELS))
struct emi_snapshot {
    lk_u64 address[EMI_SNAPSHOT_MAX];
    lk_u32 value[EMI_SNAPSHOT_MAX], count;
};

static int sample(const struct lk_hardware_io *io, struct emi_snapshot *snapshot,
                  lk_u64 address, lk_u32 *value)
{
    if (!address || (address & 3) || snapshot->count == EMI_SNAPSHOT_MAX) return -1;
    for (lk_u32 i = 0; i < snapshot->count; ++i)
        if (snapshot->address[i] == address) return -1;
    if (io->read32(address, value, io->context) || !*value || *value == ~(lk_u32)0) return -1;
    lk_u32 at = snapshot->count++;
    snapshot->address[at] = address;
    snapshot->value[at] = *value;
    return 0;
}

int lk_emi_v2_capacity(const struct lk_hardware_layout *layout,
                       const struct lk_hardware_io *io, struct lk_dram_info *dram)
{
    if (!dram) return -1;
    *dram = (struct lk_dram_info){0};
    if (!layout || !io || !io->read32 || layout->dram_kind != LK_HW_DRAM_MTK_EMI_V2 ||
        !layout->emi_count || layout->emi_count > LK_HW_MAX_EMI_CONTROLLERS) return -1;
    struct emi_snapshot snapshot = {0};
    struct lk_dram_info result = {.controllers = layout->emi_count};
    for (lk_u32 controller = 0; controller < layout->emi_count; ++controller) {
        const struct lk_emi_layout *emi = &layout->emi[controller];
        lk_u32 central;
        if (sample(io, &snapshot, emi->central, &central)) return -1;
        /* CONA's channel-enable encoding describes this EMI, not the SoC. */
        lk_u32 encoding = (central >> 8) & 3;
        if (encoding == 3) return -1;
        lk_u32 count = 1U << encoding;
        result.channels += count;
        for (lk_u32 channel = 0; channel < count; ++channel) {
            lk_u32 cona;
            if (sample(io, &snapshot, emi->channels[channel], &cona)) return -1;
            lk_u32 ranks = 1 + (cona & 1);
            if (ranks > result.ranks) result.ranks = ranks;
            for (lk_u32 rank = 0; rank < ranks; ++rank) {
                lk_u64 bytes;
                if (rank_bytes(cona, rank, &bytes) || bytes > ~(lk_u64)0 - result.bytes) return -1;
                result.bytes += bytes;
            }
        }
    }
    /* Recheck the complete snapshot after sampling all physical EMIs. No
     * writes or requests to DRAMC mode registers are needed for inventory.
     */
    for (lk_u32 i = 0; i < snapshot.count; ++i) {
        lk_u32 again;
        if (io->read32(snapshot.address[i], &again, io->context) ||
            snapshot.value[i] != again) return -1;
    }
    *dram = result;
    return 0;
}
