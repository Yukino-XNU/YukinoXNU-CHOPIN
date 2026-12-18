#include <lk/device.h>
#include <lk/memory.h>

static lk_u32 be32(const unsigned char *p)
{
    return ((lk_u32)p[0] << 24) | ((lk_u32)p[1] << 16) | ((lk_u32)p[2] << 8) | p[3];
}

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int text(const struct lk_fdt_event *event, const char *expected)
{
    lk_u32 i = 0;
    while (expected[i] && i < event->size && event->value[i] == (unsigned char)expected[i]) ++i;
    return !expected[i] && i + 1 == event->size && !event->value[i];
}

struct discovery {
    struct lk_memory_map *map;
    lk_u32 address_cells, size_cells, seen, reg_size;
    const unsigned char *reg;
    int memory, enabled;
};

static lk_u64 cells(const unsigned char *p, lk_u32 count)
{
    return count == 2 ? ((lk_u64)be32(p) << 32) | be32(p + 4) : be32(p);
}

static int collect(const struct lk_fdt_event *event, void *context)
{
    struct discovery *state = context;
    if (event->type == LK_FDT_NODE_BEGIN && event->depth == 1) {
        /* QEMU's test policy deliberately does not interpret phone carveouts. */
        if (equal(event->name, "reserved-memory")) return -3;
        state->reg = 0;
        state->memory = 0;
        state->enabled = 1;
    } else if (event->type == LK_FDT_PROPERTY && !event->depth) {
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
    } else if (event->type == LK_FDT_PROPERTY && event->depth == 1) {
        if (equal(event->name, "device_type")) state->memory = text(event, "memory");
        else if (equal(event->name, "status")) state->enabled = text(event, "okay") || text(event, "ok");
        else if (equal(event->name, "reg")) {
            if (state->reg) return -1;
            state->reg = event->value;
            state->reg_size = event->size;
        }
    } else if (event->type == LK_FDT_NODE_END && event->depth == 1 &&
               state->memory && state->enabled) {
        lk_u32 stride = (state->address_cells + state->size_cells) * 4;
        if (!state->reg || !state->reg_size || state->reg_size % stride) return -1;
        for (lk_u32 at = 0; at < state->reg_size; at += stride) {
            lk_u64 base = cells(state->reg + at, state->address_cells);
            lk_u64 size = cells(state->reg + at + state->address_cells * 4, state->size_cells);
            if (lk_memory_add_range(state->map->banks, &state->map->bank_count,
                                    LK_MEMORY_MAX_BANKS, base, size)) return -1;
        }
    }
    return 0;
}

int lk_device_memory_discover(const struct lk_fdt *tree,
                              const struct lk_memory_range *extra, lk_u32 extra_count,
                              struct lk_memory_map *map)
{
    if (!map) return -1;
    memset(map, 0, sizeof(*map));
    if (!tree || (extra_count && !extra)) return -1;
    struct discovery state = {.map = map, .address_cells = 2, .size_cells = 1};
    int status = lk_fdt_visit(tree, collect, &state);
    if (status) return status;
    if (!map->bank_count) return -1;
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
    return lk_memory_finalize(map);
}
