#include <platform/gic_hw.h>
#include <platform/gic_runtime.h>

lk_u64 lk_gic_mpidr_affinity(lk_u64 mpidr)
{
    /* GICR_TYPER[63:32] packs Aff3:Aff2:Aff1:Aff0. */
    return (mpidr & 0xffffffull) | ((mpidr >> 8) & 0xff000000ull);
}

int lk_gic_hw_scan(const struct lk_gic_runtime *r, lk_gic_hw_reader rd, void *ctx,
                   lk_u64 mpidr, struct lk_gic_hw *out)
{
    if (!out) return -1;
    *out = (struct lk_gic_hw){0};
    if (!r || !rd || r->distributor.size < 0x10000 ||
        r->redistributors.size < 0x20000 ||
        (r->distributor.base & 0xfff) || (r->redistributors.base & 0xffff) ||
        r->distributor.base > ~(lk_u64)0 - r->distributor.size ||
        r->redistributors.base > ~(lk_u64)0 - r->redistributors.size ||
        !r->cpus || r->cpus > CHOPIN_MAX_CPUS ||
        (r->gicr_stride != 0x20000 && r->gicr_stride != 0x40000)) return -2;
    out->mpidr = mpidr;
    out->mpidr_affinity = lk_gic_mpidr_affinity(mpidr);
    int current_declared = 0;
    for (lk_u32 j = 0; j < r->cpus; ++j)
        if (lk_gic_mpidr_affinity(r->mpidr[j]) == out->mpidr_affinity) current_declared = 1;
    if (!current_declared) return -9;
    if (rd(ctx, r->distributor.base + 0xffe8u, &out->pidr2)) return -3;
    out->version = (out->pidr2 >> 4) & 15u;
    if (out->version != 3 && out->version != 4) return -4;
    if (rd(ctx, r->distributor.base + 4u, &out->gicd_typer)) return -5;
    lk_u64 offset = 0;
    lk_u32 matched_cpus = 0;
    for (lk_u32 i = 0; i < LK_GIC_HW_MAX_FRAMES; ++i) {
        lk_u32 lo, hi;
        if (offset > r->redistributors.size ||
            r->redistributors.size - offset < 0x20000u) return -6;
        lk_u64 base = r->redistributors.base + offset;
        if (rd(ctx, base + 8u, &lo)) return -7;
        if (rd(ctx, base + 12u, &hi)) return -8;
        lk_u32 stride = (lo & 2u) ? 0x40000u : 0x20000u;
        if (r->gicr_stride_explicit && r->gicr_stride < stride) return -10;
        if (r->gicr_stride > stride) stride = r->gicr_stride;
        out->frames = i + 1;
        out->gicr_typer_lo[i] = lo;
        out->gicr_affinity[i] = hi;
        out->gicr_offset[i] = offset;
        out->gicr_stride[i] = stride;
        out->stride = stride;
        out->last = (lo >> 4) & 1u;
        out->vlpis = (lo >> 1) & 1u;
        if (stride > r->redistributors.size - offset) return -10;
        for (lk_u32 j = 0; j < i; ++j)
            if (out->gicr_affinity[j] == hi) return -13;
        for (lk_u32 j = 0; j < r->cpus; ++j)
            if (lk_gic_mpidr_affinity(r->mpidr[j]) == hi) matched_cpus |= 1u << j;
        if ((lk_u64)hi == out->mpidr_affinity) {
            out->matched = 1;
            out->matched_affinity = hi;
            out->matched_offset = offset;
        }
        if (out->last) {
            if (!out->matched) return -9;
            if (matched_cpus != ((1u << r->cpus) - 1u)) return -14;
            return 0;
        }
        offset += stride;
    }
    return -11;
}

int lk_gic_hw_probe(const struct lk_fdt *tree, lk_gic_hw_reader rd, void *ctx,
                    lk_u64 mpidr, struct lk_gic_hw *out)
{
    if (!out) return -1;
    *out = (struct lk_gic_hw){0};
    struct lk_gic_runtime r;
    if (lk_gic_runtime_parse(tree, &r)) return -2;
    return lk_gic_hw_scan(&r, rd, ctx, mpidr, out);
}

struct gated_io {
    const struct lk_gic_hw_io *io;
    int failed;
};
static int gate_emit(struct gated_io *g, unsigned char stage,
                     lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d)
{
    if (g->failed) return -1;
    if (g->io->emit(g->io->context, stage, a, b, c, d)) {
        g->failed = 1;
        return -1;
    }
    return 0;
}
static int gated_read(void *opaque, lk_u64 addr, lk_u32 *v)
{
    struct gated_io *g = opaque;
    if (gate_emit(g, 0x70, addr, 32, 0, 0)) return -1;
    if (g->io->read32(g->io->context, addr, v)) return -1;
    return gate_emit(g, 0x71, addr, *v, 32, 0);
}
int lk_gic_hw_diagnose(const struct lk_fdt *tree, const struct lk_gic_hw_io *io,
                       struct lk_gic_hw *h)
{
    if (!h) return -1;
    *h = (struct lk_gic_hw){0};
    if (!io || !io->read32 || !io->read_mpidr || !io->emit) return -1;
    struct lk_gic_runtime r;
    struct gated_io g = {io, 0};
    lk_u64 mpidr = 0;
    if (gate_emit(&g, 0x6e, 0, 0, 0, 0)) return -15;
    int rc = lk_gic_runtime_parse(tree, &r);
    if (rc) {
        (void)gate_emit(&g, 0x6f, (lk_u64)(long)rc, 0, 0, 0);
        return -2;
    }
    if (gate_emit(&g, 0x72, r.distributor.base, r.distributor.size,
                  r.redistributors.base, r.redistributors.size) ||
        gate_emit(&g, 0x73, r.cpus, 0, 0, 0)) return -15;
    for (lk_u32 i = 0; i < r.cpus; ++i)
        if (gate_emit(&g, 0x74, i, r.cpu_reg[i], lk_gic_mpidr_affinity(r.mpidr[i]), 0)) return -15;
    if (gate_emit(&g, 0x75, 0, 0, 0, 0)) return -15;
    if (io->read_mpidr(io->context, &mpidr)) return -16;
    if (gate_emit(&g, 0x76, mpidr, lk_gic_mpidr_affinity(mpidr), 0, 0)) return -15;
    rc = lk_gic_hw_scan(&r, gated_read, &g, mpidr, h);
    if (g.failed) return -15;
    if (!rc) {
        if (gate_emit(&g, 0x77, h->version, h->frames, h->pidr2, h->gicd_typer)) return -15;
        for (lk_u32 i = 0; i < h->frames; ++i)
            if (gate_emit(&g, 0x78, h->gicr_offset[i], h->gicr_stride[i],
                          h->gicr_typer_lo[i], h->gicr_affinity[i])) return -15;
    }
    if (gate_emit(&g, 0x6f, (lk_u64)(long)rc, mpidr, h->matched_affinity, h->matched_offset)) return -15;
    return rc;
}
