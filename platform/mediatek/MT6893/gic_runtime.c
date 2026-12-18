#include <platform/gic_runtime.h>

static int eq(const char *a, const char *b){while(*a&&*a==*b){++a;++b;}return *a==0&&*b==0;}
static int cpu_name(const char *n){return n && n[0]=='c'&&n[1]=='p'&&n[2]=='u'&&n[3]=='@';}
static lk_u64 leak(const unsigned char *p,unsigned n){lk_u64 v=0;for(unsigned i=0;i<n&&i<8;i++)v=(v<<8)|p[i];return v;}

struct gic_ctx {
    int in_cpus, seen_cpus, in_cpu, is_cpu, have_reg;
    lk_u32 address_cells, size_cells, reg_value;
    lk_u32 gic_nodes, gic_compatible, gic_bad, gic_stride, gic_stride_explicit;
    lk_u32 node_regions, node_stride, node_stride_explicit;
    lk_u32 cpus;
    lk_u64 mpidr[CHOPIN_MAX_CPUS];
    lk_u32 reg[CHOPIN_MAX_CPUS];
};
static int visit(const struct lk_fdt_event *e, void *opaque)
{
    struct gic_ctx *c = opaque;
    if (e->type == LK_FDT_NODE_BEGIN) {
        if (e->depth == 1) {
            c->gic_compatible = c->gic_bad = c->node_stride_explicit = 0;
            c->node_regions = 1; c->node_stride = 0x20000;
        }
        if (e->depth == 1 && eq(e->name, "cpus")) {
            if (c->seen_cpus) return -1;
            c->in_cpus = c->seen_cpus = 1;
        } else if (c->in_cpus && e->depth == 2 && cpu_name(e->name)) {
            c->in_cpu = 1; c->is_cpu = 0; c->have_reg = 0;
        }
        return 0;
    }
    if (e->type == LK_FDT_NODE_END) {
        if (c->in_cpu && e->depth == 2) {
            if (!c->is_cpu || !c->have_reg || c->cpus == CHOPIN_MAX_CPUS) return -1;
            c->reg[c->cpus] = c->reg_value;
            c->mpidr[c->cpus] = lk_gic_runtime_mpidr_from_reg(c->reg_value);
            ++c->cpus;
            c->in_cpu = 0;
        }
        if (c->in_cpus && e->depth == 1) c->in_cpus = 0;
        if (e->depth == 1 && c->gic_compatible) {
            if (++c->gic_nodes != 1 || c->gic_bad || c->node_regions != 1) return -1;
            c->gic_stride = c->node_stride;
            c->gic_stride_explicit = c->node_stride_explicit;
        }
        return 0;
    }
    if (!e->name) return 0;
    if (e->depth == 1) {
        if (eq(e->name, "compatible")) {
            for (lk_u32 at = 0; at < e->size;) {
                lk_u32 start = at;
                while (at < e->size && e->value[at]) ++at;
                if (at == e->size) { c->gic_bad = 1; break; }
                if (at - start == 10 && eq((const char *)e->value + start, "arm,gic-v3"))
                    c->gic_compatible = 1;
                ++at;
            }
        } else if (eq(e->name, "#redistributor-regions")) {
            if (e->size != 4) c->gic_bad = 1;
            else c->node_regions = (lk_u32)leak(e->value, 4);
        } else if (eq(e->name, "redistributor-stride")) {
            lk_u64 stride = leak(e->value, e->size);
            if (e->size != 8 || (stride != 0x20000 && stride != 0x40000)) c->gic_bad = 1;
            else { c->node_stride = (lk_u32)stride; c->node_stride_explicit = 1; }
        }
    }
    if (c->in_cpus && e->depth == 1) {
        if (eq(e->name, "#address-cells")) {
            if (e->size != 4) return -1;
            c->address_cells = (lk_u32)leak(e->value, 4);
            if (c->address_cells != 1 && c->address_cells != 2) return -1;
        }
        if (eq(e->name, "#size-cells")) {
            if (e->size != 4 || leak(e->value, 4) != 0) return -1;
            c->size_cells = 0;
        }
    }
    if (!c->in_cpu || e->depth != 2) return 0;
    if (eq(e->name, "device_type")) {
        if (e->size != 4 || e->value[0]!='c' || e->value[1]!='p' ||
            e->value[2]!='u' || e->value[3]) return -1;
        c->is_cpu = 1;
    }
    if (eq(e->name, "reg")) {
        if (c->have_reg || (c->address_cells != 1 && c->address_cells != 2) ||
            c->size_cells != 0 || e->size != c->address_cells * 4) return -1;
        lk_u64 v = leak(e->value, e->size);
        /* The current CHOPIN CPU resource profile allows only low 12 affinity bits. */
        if (v > 0xfffu) return -1;
        c->reg_value = (lk_u32)v;
        c->have_reg = 1;
    }
    return 0;
}
lk_u64 lk_gic_runtime_mpidr_from_reg(lk_u32 reg)
{
    /* CHOPIN FDT encodes CPU affinity in the low 12 bits. */
    return 0x80000000ull | (lk_u64)(reg & 0xfffu);
}
int lk_gic_runtime_parse(const struct lk_fdt *tree, struct lk_gic_runtime *out)
{
    if (!tree || !out) return -1;
    *out = (struct lk_gic_runtime){0};
    struct lk_memory_range r[4];
    lk_u32 n = 0;
    if (lk_fdt_root_resources(tree, "arm,gic-v3", CHOPIN_GICD_BASE, r, 4, &n))
        return -2;
    if (n < 2) return -3;
    out->distributor = r[0];
    out->redistributors = r[1];
    out->version = 3;
    out->gicr_stride = 0x20000;
    struct gic_ctx c = {.size_cells = 0xffffffffu};
    if (lk_fdt_visit(tree, visit, &c)) return -4;
    if (c.cpus != CHOPIN_MAX_CPUS || c.gic_nodes != 1) return -5;
    out->gicr_stride = c.gic_stride;
    out->gicr_stride_explicit = c.gic_stride_explicit;
    out->cpus = c.cpus;
    for (lk_u32 i = 0; i < c.cpus; ++i) {
        out->mpidr[i] = c.mpidr[i];
        out->cpu_reg[i] = c.reg[i];
    }
    return lk_gic_runtime_validate(out);
}
int lk_gic_runtime_validate(const struct lk_gic_runtime *in)
{
    if (!in || in->version != 3 || !in->cpus || in->cpus > CHOPIN_MAX_CPUS)
        return -1;
    if (in->distributor.base != CHOPIN_GICD_BASE ||
        in->distributor.size != CHOPIN_GICD_SIZE ||
        in->redistributors.base != CHOPIN_GICR_BASE ||
        in->redistributors.size != CHOPIN_GICR_SIZE)
        return -2;
    if ((in->distributor.base & 0xfff) || (in->redistributors.base & 0xfff))
        return -3;
    if (in->distributor.size > ~(lk_u64)0 - in->distributor.base ||
        in->redistributors.size > ~(lk_u64)0 - in->redistributors.base)
        return -4;
    if ((in->gicr_stride != 0x20000 && in->gicr_stride != 0x40000) ||
        (lk_u64)in->cpus * in->gicr_stride > in->redistributors.size)
        return -5;
    for (lk_u32 i = 0; i < in->cpus; ++i) {
        if (in->cpu_reg[i] > 0xfffu || in->mpidr[i] != lk_gic_runtime_mpidr_from_reg(in->cpu_reg[i])) return -6;
        for (lk_u32 j = 0; j < i; ++j)
            if (in->mpidr[i] == in->mpidr[j]) return -7;
    }
    return 0;
}
