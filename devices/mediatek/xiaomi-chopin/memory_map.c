#include <lk/device.h>
#include <lk/memory.h>

int lk_chopin_emi_ranges(struct lk_memory_range out[2]);
int lk_chopin_scp_range(struct lk_memory_range *out);
static struct lk_memory_range ch_emi_ranges[2];
static int ch_emi_valid;
static struct lk_memory_range ch_scp_range;
static int ch_scp_valid;

/* Chopin memory planning, derived only from the live FDT.
 *
 * The handset's device tree uses #address-cells/#size-cells = 2/2, one
 * "memory" node at 0x40000000 sized 0x2_00000000 (8 GiB), and a
 * /reserved-memory node whose children are a mix of:
 *   - carveouts with a "reg" property (ramoops 0x48090000/0xe0000,
 *     framebuffer 0x77a20000/0x27e0000, ATF/TEE/GZ/SSPM/... 31 ranges), and
 *   - future-allocation stubs that carry "size"/"alloc-ranges" but no "reg".
 *
 * Policy, mirroring the official corot device:
 *   - every "reg" carveout becomes reserved;
 *   - a child with "size"/"alloc-ranges" is counted as dynamic and NOT
 *     reserved (it is an allocation request, not an existing range);
 *   - a child with neither a "reg" nor a "size"/"alloc-ranges" bound is a hard
 *     error: without a physical bound we must not publish usable RAM.
 *
 * Nothing here allocates or writes physical memory.
 */

static lk_u32 be32(const unsigned char *p)
{
    return ((lk_u32)p[0] << 24) | ((lk_u32)p[1] << 16) | ((lk_u32)p[2] << 8) | p[3];
}

static int equal(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int text(const struct lk_fdt_event *event, const char *expected)
{
    lk_u32 i = 0;
    while (expected[i] && i < event->size && event->value[i] == (unsigned char)expected[i]) ++i;
    return !expected[i] && i + 1 == event->size && !event->value[i];
}

static lk_u64 cells(const unsigned char *p, lk_u32 count)
{
    return count == 2 ? ((lk_u64)be32(p) << 32) | be32(p + 4) : be32(p);
}

static int add_tuples(struct lk_memory_range *ranges, lk_u32 *count, lk_u32 capacity,
                      const unsigned char *reg, lk_u32 size, lk_u32 address_cells,
                      lk_u32 size_cells)
{
    if (!reg || !size) return -1;
    lk_u32 stride = (address_cells + size_cells) * 4;
    if (size % stride) return -1;
    for (lk_u32 at = 0; at < size; at += stride) {
        lk_u64 base = cells(reg + at, address_cells);
        lk_u64 length = cells(reg + at + address_cells * 4, size_cells);
        if (lk_memory_add_range(ranges, count, capacity, base, length)) return -1;
    }
    return 0;
}

struct discovery {
    struct lk_memory_map *map;
    lk_u32 address_cells, size_cells, seen, dynamic_count;
    int in_reserved;
    int memory, enabled, has_reg;
    const unsigned char *reg;
    lk_u32 reg_size;
    int child, child_has_reg, child_dynamic;
    const unsigned char *child_reg;
    lk_u32 child_reg_size;
};

static int collect(const struct lk_fdt_event *event, void *context)
{
    struct discovery *state = context;
    if (event->type == LK_FDT_NODE_BEGIN) {
        if (event->depth == 1) {
            state->memory = 0;
            state->enabled = 1;
            state->has_reg = 0;
            state->reg = 0;
            state->reg_size = 0;
            state->in_reserved = equal(event->name, "reserved-memory");
        } else if (event->depth == 2 && state->in_reserved) {
            state->child = 1;
            state->child_has_reg = 0;
            state->child_dynamic = 0;
            state->child_reg = 0;
            state->child_reg_size = 0;
        }
        return 0;
    }
    if (event->type == LK_FDT_PROPERTY) {
        if (!event->depth) {
            int address = equal(event->name, "#address-cells");
            if (address || equal(event->name, "#size-cells")) {
                lk_u32 bit = address ? 1 : 2;
                if ((state->seen & bit) || event->size != 4) return -1;
                state->seen |= bit;
                lk_u32 count = be32(event->value);
                if (count < 1 || count > 2) return -3;
                if (address) state->address_cells = count;
                else state->size_cells = count;
            }
        } else if (event->depth == 1) {
            if (equal(event->name, "device_type")) state->memory = text(event, "memory");
            else if (equal(event->name, "status"))
                state->enabled = text(event, "okay") || text(event, "ok");
            else if (equal(event->name, "reg")) {
                if (state->has_reg) return -1;
                state->has_reg = 1;
                state->reg = event->value;
                state->reg_size = event->size;
            }
        } else if (event->depth == 2 && state->child) {
            if (equal(event->name, "reg")) {
                if (state->child_has_reg) return -1;
                state->child_has_reg = 1;
                state->child_reg = event->value;
                state->child_reg_size = event->size;
            } else if (equal(event->name, "size") || equal(event->name, "alloc-ranges")) {
                state->child_dynamic = 1;
            }
        }
        return 0;
    }
    if (event->type == LK_FDT_NODE_END) {
        if (event->depth == 2 && state->child) {
            state->child = 0;
            if (state->child_has_reg) {
                if (add_tuples(state->map->reserved, &state->map->reserved_count,
                               LK_MEMORY_MAX_RESERVED, state->child_reg,
                               state->child_reg_size, state->address_cells,
                               state->size_cells)) return -1;
            } else if (!state->child_dynamic) {
                return -3;
            } else {
                ++state->dynamic_count;
            }
        } else if (event->depth == 1) {
            if (state->memory && state->enabled && state->has_reg &&
                add_tuples(state->map->banks, &state->map->bank_count,
                           LK_MEMORY_MAX_BANKS, state->reg, state->reg_size,
                           state->address_cells, state->size_cells)) return -1;
            state->in_reserved = 0;
        }
        return 0;
    }
    return 0;
}

static int claim_emi_window(struct lk_memory_map *map, lk_u64 size, lk_u64 align,
                            lk_u64 lo0, lk_u64 hi0, lk_u64 lo1, lk_u64 hi1,
                            struct lk_memory_range *out)
{
    lk_u64 base = 0;
    if (lk_memory_find(map, size, align, lo0, hi0, &base) != 0 &&
        lk_memory_find(map, size, align, lo1, hi1, &base) != 0)
        return -1;
    struct lk_memory_range r = {base, size};
    if (lk_memory_claim(map, r))
        return -1;
    *out = r;
    return 0;
}

int lk_chopin_emi_ranges(struct lk_memory_range out[2])
{
    if (!out || !ch_emi_valid)
        return -1;
    out[0] = ch_emi_ranges[0];
    out[1] = ch_emi_ranges[1];
    return 0;
}

int lk_chopin_scp_range(struct lk_memory_range *out)
{
    if (!out || !ch_scp_valid)
        return -1;
    *out = ch_scp_range;
    return 0;
}

int lk_device_memory_discover(const struct lk_fdt *tree,
                              const struct lk_memory_range *extra, lk_u32 extra_count,
                              struct lk_memory_map *map)
{
    ch_emi_valid = 0;
    ch_emi_ranges[0] = (struct lk_memory_range){0};
    ch_emi_ranges[1] = (struct lk_memory_range){0};
    ch_scp_valid = 0;
    ch_scp_range = (struct lk_memory_range){0};
    if (!map) return -1;
    memset(map, 0, sizeof(*map));
    if (!tree || (extra_count && !extra)) return -1;
    struct discovery state = {.map = map, .address_cells = 2, .size_cells = 1};
    int status = lk_fdt_visit(tree, collect, &state);
    if (status) return status;
    if (!map->bank_count) return -1;
    map->dynamic_count = state.dynamic_count;
    for (lk_u32 i = 0; i < tree->reserve_count; ++i) {
        lk_u64 base, size;
        if (lk_fdt_reservation(tree, i, &base, &size) ||
            lk_memory_add_range(map->reserved, &map->reserved_count,
                                LK_MEMORY_MAX_RESERVED, base, size)) return -1;
    }
    for (lk_u32 i = 0; i < extra_count; ++i) {
        if (lk_memory_add_range(map->reserved, &map->reserved_count,
                                LK_MEMORY_MAX_RESERVED, extra[i].base, extra[i].size)) return -1;
    }
    if (lk_memory_finalize(map)) return -1;
    /* Reserve consys-reserve-memory (0x450000, 1MB align, [0x50000000..0x90000000))
     * and wifi-reserve-memory (0xf20000, 16MB align, [0x40000000..0xc0000000)),
     * strictly clear of XNU (0x42000000), initrd (0x51100000), and FB (0x77a20000). */
    struct lk_memory_range emi[2] = {{0}, {0}};
    if (claim_emi_window(map, 0x450000ULL, 0x100000ULL,
                         0x80000000ULL, 0x90000000ULL,
                         0x58000000ULL, 0x77000000ULL, &emi[0]) == 0 &&
        claim_emi_window(map, 0xf20000ULL, 0x1000000ULL,
                         0xa0000000ULL, 0xc0000000ULL,
                         0x80000000ULL, 0xa0000000ULL, &emi[1]) == 0) {
        ch_emi_ranges[0] = emi[0];
        ch_emi_ranges[1] = emi[1];
        ch_emi_valid = 1;
    }
    struct lk_memory_range scp = {0};
    if (claim_emi_window(map, 0x500000ULL, 0x1000000ULL,
                         0x81000000ULL, 0x90000000ULL,
                         0x58000000ULL, 0x77000000ULL, &scp) == 0) {
        ch_scp_range = scp;
        ch_scp_valid = 1;
    }
    return 0;
}
