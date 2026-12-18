#include <lk/endian.h>
#include <lk/memory.h>
#include <lk/memory_map.h>
#include <lk/device.h>

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int property_string(const struct lk_fdt_event *event, const char *wanted)
{
    lk_u32 i = 0;
    while (wanted[i] && i < event->size && event->value[i] == (unsigned char)wanted[i]) ++i;
    return !wanted[i] && i + 1 == event->size && event->value[i] == 0;
}

struct node {
    const unsigned char *reg, *allocation;
    lk_u32 reg_size, allocation_size, address_cells, size_cells;
    lk_u32 seen;
    int memory, container, enabled, dynamic;
};

struct discovery {
    struct lk_memory_map *map;
    struct node nodes[3];
    int reserved_seen;
};

enum { SEEN_REG = 1, SEEN_ADDRESS = 2, SEEN_SIZE = 4, SEEN_RANGES = 8,
       SEEN_DYNAMIC = 16, SEEN_ALLOCATION = 32, SEEN_STATUS = 64, SEEN_TYPE = 128 };

static int once(struct node *node, lk_u32 field)
{
    if (node->seen & field) return -1;
    node->seen |= field;
    return 0;
}

static lk_u64 cells(const unsigned char *p, lk_u32 count)
{
    lk_u64 value = lk_read_be32(p);
    return count == 2 ? (value << 32) | lk_read_be32(p + 4) : value;
}

static int tuples(struct discovery *state, const unsigned char *data, lk_u32 size,
                  lk_u32 address_cells, lk_u32 size_cells, int memory)
{
    lk_u32 stride = (address_cells + size_cells) * 4;
    if (!data || !size || size % stride) return -1;
    for (lk_u32 at = 0; at < size; at += stride) {
        lk_u64 base = cells(data + at, address_cells);
        lk_u64 length = cells(data + at + address_cells * 4, size_cells);
        int status = memory ? lk_memory_add_range(state->map->banks, &state->map->bank_count,
                                  LK_MEMORY_MAX_BANKS, base, length) :
                              lk_memory_add_range(state->map->reserved, &state->map->reserved_count,
                                  LK_MEMORY_MAX_RESERVED, base, length);
        if (status) return status;
    }
    return 0;
}

static int collect(const struct lk_fdt_event *event, void *context)
{
    struct discovery *state = context;
    if (event->depth > 2) return 0;
    struct node *node = &state->nodes[event->depth];
    if (event->type == LK_FDT_NODE_BEGIN) {
        memset(node, 0, sizeof(*node));
        node->address_cells = 2;
        node->size_cells = 1;
        node->enabled = 1;
        if (event->depth == 1 && equal(event->name, "reserved-memory")) {
            if (state->reserved_seen) return -1;
            state->reserved_seen = node->container = 1;
        }
        if (event->depth == 2 && state->nodes[1].container) {
            struct node *parent = &state->nodes[1];
            if ((parent->seen & (SEEN_ADDRESS | SEEN_SIZE | SEEN_RANGES)) !=
                (SEEN_ADDRESS | SEEN_SIZE | SEEN_RANGES) ||
                parent->address_cells != state->nodes[0].address_cells ||
                parent->size_cells != state->nodes[0].size_cells) return -3;
        }
    } else if (event->type == LK_FDT_PROPERTY) {
        int relevant = !event->depth || event->depth == 1 || state->nodes[1].container;
        if (!relevant) return 0;
        if (equal(event->name, "#address-cells") || equal(event->name, "#size-cells")) {
            int address = equal(event->name, "#address-cells");
            if (once(node, address ? SEEN_ADDRESS : SEEN_SIZE) || event->size != 4) return -1;
            lk_u32 count = lk_read_be32(event->value);
            /* Other root children may legally use zero size cells; they are not decoded. */
            if ((!event->depth || node->container) && (count < 1 || count > 2)) return -3;
            if (address) node->address_cells = count;
            else node->size_cells = count;
        } else if (equal(event->name, "reg")) {
            if (once(node, SEEN_REG)) return -1;
            node->reg = event->value;
            node->reg_size = event->size;
        } else if (equal(event->name, "device_type")) {
            if (once(node, SEEN_TYPE)) return -1;
            node->memory = property_string(event, "memory");
        } else if (equal(event->name, "status")) {
            if (once(node, SEEN_STATUS)) return -1;
            node->enabled = property_string(event, "okay") || property_string(event, "ok");
        } else if (node->container && equal(event->name, "ranges")) {
            if (once(node, SEEN_RANGES)) return -1;
            if (event->size) return -3;
        } else if (event->depth == 2 && state->nodes[1].container) {
            if (equal(event->name, "size")) {
                if (once(node, SEEN_DYNAMIC) || event->size != state->nodes[1].size_cells * 4)
                    return -1;
                node->dynamic = cells(event->value, state->nodes[1].size_cells) != 0;
            } else if (equal(event->name, "alloc-ranges")) {
                if (once(node, SEEN_ALLOCATION)) return -1;
                node->allocation = event->value;
                node->allocation_size = event->size;
            }
        }
    } else if (event->type == LK_FDT_NODE_END) {
        if (event->depth == 1 && node->memory && node->enabled) {
            return tuples(state, node->reg, node->reg_size, state->nodes[0].address_cells,
                          state->nodes[0].size_cells, 1);
        }
        if (event->depth == 2 && state->nodes[1].container) {
            struct node *parent = &state->nodes[1];
            /* Conservatively keep even disabled/reusable static reservations. */
            if (node->reg) {
                return tuples(state, node->reg, node->reg_size,
                              parent->address_cells, parent->size_cells, 0);
            }
            if (node->dynamic) {
                /* size/alloc-ranges requests a future Linux allocation;
                 * alloc-ranges is not an already reserved physical interval.
                 * This loader never starts those Linux drivers. Real firmware
                 * reservations still come from reg and the FDT reserve map. */
                if(node->allocation){
                    lk_u32 stride=(parent->address_cells+parent->size_cells)*4;
                    if(!node->allocation_size || node->allocation_size%stride)return -1;
                    for(lk_u32 at=0;at<node->allocation_size;at+=stride){
                        lk_u64 base=cells(node->allocation+at,parent->address_cells);
                        lk_u64 size=cells(node->allocation+at+parent->address_cells*4,parent->size_cells);
                        if(!size || size>~(lk_u64)0-base)return -1;
                    }
                }
                ++state->map->dynamic_count;
                return 0;
            }
            return -3; /* No known physical bound: do not publish usable RAM. */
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
    struct discovery state = {.map = map};
    int status = lk_fdt_visit(tree, collect, &state);
    if (status) return status;
    if (!map->bank_count) return -1;
    for (lk_u32 i = 0; i < tree->reserve_count; ++i) {
        lk_u64 base, size;
        if (lk_fdt_reservation(tree, i, &base, &size) ||
            lk_memory_add_range(map->reserved, &map->reserved_count, LK_MEMORY_MAX_RESERVED, base, size)) return -1;
    }
    for (lk_u32 i = 0; i < extra_count; ++i) {
        if (lk_memory_add_range(map->reserved, &map->reserved_count, LK_MEMORY_MAX_RESERVED,
                extra[i].base, extra[i].size)) return -1;
    }
    return lk_memory_finalize(map);
}

#ifdef LK_DIAGNOSTIC_RAMOOPS
/* Installed corot Android 13 / 5.15 firmware profile, read back 2026-10-23.
 * ECC=0, record=0x1000, console=0x40000, ftrace=0x1000, pmsg=0x10000.
 * Console follows floor((total-console-ftrace-pmsg)/record) dump zones.
 * The ftrace default matters: console starts at 0x4811f000, not 0x48120000.
 * Keep these device-specific addresses out of the generic logging module.
 */
struct persistent_discovery {
    int reserved, target, found, no_map, compatible, reg, status;
    lk_u32 root_address, root_size, reserved_address, reserved_size, ranges;
};

static int persistent_name(const char *name)
{
    const char prefix[] = "mblock-";
    for (lk_u32 i = 0; i < sizeof(prefix) - 1; ++i)
        if (*name++ != prefix[i]) return 0;
    if (*name < '0' || *name > '9') return 0;
    while (*name >= '0' && *name <= '9') ++name;
    /* mblock numbering can change with the bootloader reservation order. */
    return equal(name, "-pstore");
}

static int persistent_node(const struct lk_fdt_event *event, void *context)
{
    struct persistent_discovery *state = context;
    if (event->type == LK_FDT_NODE_BEGIN) {
        if (event->depth == 1) state->reserved = equal(event->name, "reserved-memory");
        if (event->depth == 2) {
            state->target = state->reserved && persistent_name(event->name);
            if (state->target) {
                if (state->found++) return -1;
                state->status = 1;
            }
        }
    } else if (event->type == LK_FDT_PROPERTY) {
        if (!event->depth || (event->depth == 1 && state->reserved)) {
            if (equal(event->name, "#address-cells") || equal(event->name, "#size-cells")) {
                if (event->size != 4 || lk_read_be32(event->value) != 2) return -1;
                lk_u32 *field;
                if (!event->depth) field = equal(event->name, "#address-cells") ?
                    &state->root_address : &state->root_size;
                else field = equal(event->name, "#address-cells") ?
                    &state->reserved_address : &state->reserved_size;
                if ((*field)++) return -1;
            } else if (event->depth == 1 && equal(event->name, "ranges")) {
                if (state->ranges++ || event->size) return -1;
            }
        }
        if (event->depth == 2 && state->target) {
            if (equal(event->name, "reg")) {
                if (state->reg++ || event->size != 16 || lk_read_be32(event->value) ||
                    lk_read_be32(event->value + 4) != 0x48090000 || lk_read_be32(event->value + 8) ||
                    lk_read_be32(event->value + 12) != 0xe0000) return -1;
            } else if (equal(event->name, "compatible")) {
                if (state->compatible++ || !property_string(event, "mediatek,pstore")) return -1;
            } else if (equal(event->name, "no-map")) {
                if (state->no_map++ || event->size) return -1;
            } else if (equal(event->name, "status")) {
                /* This profile has no status property. Reject overrides. */
                state->status = 0;
            }
        }
    }
    return 0;
}

static int profile_parameters(const struct lk_fdt *tree)
{
    const unsigned char *data;
    lk_u32 size;
    if (lk_fdt_chosen_property(tree, "bootargs", &data, &size) || !size ||
        size > 65536 || data[size - 1]) return -1;
    const char keys[][24] = {"ramoops.mem_address", "ramoops.mem_size",
        "ramoops.console_size", "ramoops.pmsg_size", "ramoops.record_size",
        "ramoops.ftrace_size", "ramoops.ecc", "ramoops.mem_type"};
    const lk_u64 expected[] = {0x48090000, 0xe0000, 0x40000, 0x10000, 0x1000, 0x1000, 0, 0};
    lk_u32 seen = 0;
    for (lk_u32 at = 0; at < size - 1;) {
        if (!data[at]) return -1;
        if (data[at] == ' ' || data[at] == '\t') { ++at; continue; }
        lk_u32 end = at;
        while (end < size - 1 && data[end] != ' ' && data[end] != '\t') {
            if (!data[end]) return -1;
            ++end;
        }
        for (lk_u32 key = 0; key < sizeof(expected) / sizeof(expected[0]); ++key) {
            lk_u32 length = 0;
            while (keys[key][length]) ++length;
            if (end - at <= length || data[at + length] != '=') continue;
            lk_u32 i;
            for (i = 0; i < length && data[at + i] == (unsigned char)keys[key][i]; ++i) {}
            if (i != length) continue;
            if (seen & (1U << key)) return -1;
            seen |= 1U << key;
            lk_u32 digit_at = at + length + 1, base = 10;
            if (end - digit_at > 2 && data[digit_at] == '0' && data[digit_at + 1] == 'x') {
                base = 16;
                digit_at += 2;
            }
            if (digit_at == end) return -1;
            lk_u64 value = 0;
            for (; digit_at < end; ++digit_at) {
                unsigned char c = data[digit_at];
                lk_u32 digit = c >= '0' && c <= '9' ? c - '0' :
                    c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                    c >= 'A' && c <= 'F' ? c - 'A' + 10 : 16;
                if (digit >= base || value > (~(lk_u64)0 - digit) / base) return -1;
                value = value * base + digit;
            }
            if (value != expected[key]) return -1;
        }
        at = end;
    }
    return (seen & 15) == 15 ? 0 : -1;
}

int lk_device_persistent_console(const struct lk_fdt *tree, struct lk_memory_range *range)
{
    if (!tree || !range) return -1;
    struct persistent_discovery state = {0};
    if (lk_fdt_visit(tree, persistent_node, &state)) return -1;
    if (state.found != 1) return -2;
    if (profile_parameters(tree)) return -3;
    if (!state.no_map || !state.compatible || !state.reg ||
        !state.status || !state.root_address || !state.root_size ||
        !state.reserved_address || !state.reserved_size || !state.ranges) return -4;
    *range = (struct lk_memory_range){0x4811f000, 0x40000};
    return 0;
}
#endif
