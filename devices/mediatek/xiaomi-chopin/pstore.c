#include <lk/device.h>
#include <lk/memory_map.h>

/* chopin ramoops console policy (diagnostic builds only).
 *
 * The MediaTek pstore window at 0x48090000/0xe0000 is shared by several
 * persistent_ram zones.  The LK may only ever use the *console* zone, so this
 * policy derives its exact window from the live bootargs plus the kernel's own
 * defaults instead of using the window base:
 *
 *   dump zones | console | bconsole (A13 MTK extension) | ftrace | pmsg
 *
 * Zone order and sizing come from the device's kernel source (fs/pstore/ram.c):
 *   dump_mem_sz = mem_size - 2*console - ftrace - pmsg
 *   cnt = dump_mem_sz / record_size; zone_sz = dump_mem_sz / cnt
 *   console starts after cnt*zone_sz bytes.
 * Parameters missing from the bootargs keep their module defaults
 * (fs/pstore/ram.c: record_size/ftrace_size default to MIN_MEM_SIZE = 4096,
 * ecc and mem_type default to 0).  The device's captured
 * /sys/module/ramoops/parameters shows exactly: console 0x40000, ftrace 0x1000,
 * pmsg 0x10000, record_size 0x1000, ecc 0.
 *
 * For chopin that gives dump 0x4F000 (79 zones of 4096) and the console zone at
 * **0x480DF000/0x40000** (262132 data bytes), followed by bconsole at
 * 0x4811F000, ftrace at 0x4815F000 and pmsg at 0x48160000.  This is not the
 * ramoops base and not 0x480E0000: omitting the 4 KiB ftrace zone would write
 * into the last dump zone.
 *
 * Note: binding the official backend replaces this zone's previous console
 * content (header start/size are reset).  It is a fresh diagnostic channel,
 * never a lossless preservation of the kernel's old log.
 */
#ifdef LK_DIAGNOSTIC_RAMOOPS

#define RAMOOPS_DEFAULT_MEM_SIZE 4096ULL   /* fs/pstore/ram.c MIN_MEM_SIZE */
#define RAMOOPS_MAX_ZONE (1024ULL * 1024ULL)

static int pstore_equal(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int pstore_property_text(const struct lk_fdt_event *event, const char *expected)
{
    lk_u32 i = 0;
    while (expected[i] && i < event->size && event->value[i] == (unsigned char)expected[i]) ++i;
    return !expected[i] && i + 1 == event->size && !event->value[i];
}

static lk_u32 pstore_be32(const unsigned char *p)
{
    return ((lk_u32)p[0] << 24) | ((lk_u32)p[1] << 16) | ((lk_u32)p[2] << 8) | p[3];
}

static int ends_with_pstore(const char *name)
{
    static const char suffix[] = "-pstore";
    lk_u32 length = 0;
    while (name && name[length]) ++length;
    const lk_u32 suffix_length = sizeof(suffix) - 1;
    if (length < suffix_length) return 0;
    for (lk_u32 i = 0; i < suffix_length; ++i)
        if (name[length - suffix_length + i] != suffix[i]) return 0;
    return 1;
}

struct persistent_node {
    lk_u32 address_cells, size_cells, count;
    int inside, matching, enabled, has_reg, has_nomap, has_ranges;
    int saved_nomap, saved_enabled;
    const unsigned char *reg;
    lk_u32 reg_size;
    lk_u64 base, size;
};

static int persistent_visit(const struct lk_fdt_event *event, void *context)
{
    struct persistent_node *state = context;
    if (event->type == LK_FDT_NODE_BEGIN) {
        if (event->depth == 1) {
            state->inside = pstore_equal(event->name, "reserved-memory");
            if (state->inside) state->has_ranges = 0;
        } else if (event->depth == 2 && state->inside) {
            state->matching = ends_with_pstore(event->name);
            state->enabled = 1;
            state->has_reg = state->has_nomap = 0;
            state->reg = 0;
            state->reg_size = 0;
        }
        return 0;
    }
    if (event->type == LK_FDT_PROPERTY) {
        if (!event->depth) {
            if (pstore_equal(event->name, "#address-cells") && event->size == 4)
                state->address_cells = pstore_be32(event->value);
            else if (pstore_equal(event->name, "#size-cells") && event->size == 4)
                state->size_cells = pstore_be32(event->value);
        } else if (event->depth == 1 && state->inside) {
            if (pstore_equal(event->name, "ranges")) state->has_ranges = 1;
        } else if (event->depth == 2 && state->inside && state->matching) {
            if (pstore_equal(event->name, "reg")) {
                if (state->has_reg) return -1;
                state->has_reg = 1;
                state->reg = event->value;
                state->reg_size = event->size;
            } else if (pstore_equal(event->name, "no-map")) {
                state->has_nomap = 1;
            } else if (pstore_equal(event->name, "status")) {
                state->enabled = pstore_property_text(event, "okay") ||
                                 pstore_property_text(event, "ok");
            } else if (pstore_equal(event->name, "compatible")) {
                if (!pstore_property_text(event, "mediatek,pstore")) state->matching = 0;
            }
        }
        return 0;
    }
    if (event->type == LK_FDT_NODE_END && event->depth == 2 && state->inside && state->matching) {
        lk_u32 stride = (state->address_cells + state->size_cells) * 4;
        if (!state->has_reg || !state->reg || !state->enabled ||
            !stride || state->reg_size != stride) return -1;
        state->base = state->address_cells == 2
            ? ((lk_u64)pstore_be32(state->reg) << 32) | pstore_be32(state->reg + 4)
            : pstore_be32(state->reg);
        const unsigned char *at = state->reg + state->address_cells * 4;
        state->size = state->size_cells == 2
            ? ((lk_u64)pstore_be32(at) << 32) | pstore_be32(at + 4) : pstore_be32(at);
        if (!state->base || !state->size || state->size > ~(lk_u64)0 - state->base) return -1;
        /* Snapshot per-node flags: the fields are reused by the next sibling. */
        state->saved_nomap = state->has_nomap;
        state->saved_enabled = state->enabled;
        ++state->count;
    }
    return 0;
}

static int key_matches(const unsigned char *data, lk_u32 at, lk_u32 end,
                       const char *key, lk_u32 key_length)
{
    if (end - at <= key_length) return 0;
    for (lk_u32 i = 0; i < key_length; ++i)
        if (data[at + i] != (unsigned char)key[i]) return 0;
    return data[at + key_length] == '=';
}

/* Parse "key=value" (hex or decimal) from the live bootargs.  No allocation and
 * no tolerance for a second occurrence or trailing junk. */
static int bootargs_number(const unsigned char *data, lk_u32 length, const char *key,
                           lk_u64 *value)
{
    lk_u32 key_length = 0;
    while (key[key_length]) ++key_length;
    lk_u32 at = 0;
    int found = 0, seen = 0;
    while (at < length) {
        while (at < length && (data[at] == ' ' || data[at] == 0)) ++at;
        lk_u32 end = at;
        while (end < length && data[end] && data[end] != ' ') ++end;
        if (end > at && key_matches(data, at, end, key, key_length)) {
            if (seen) return -1;
            seen = 1;
            lk_u32 cursor = at + key_length + 1, base = 10;
            if (cursor + 2 <= end && data[cursor] == '0' &&
                (data[cursor + 1] == 'x' || data[cursor + 1] == 'X')) {
                base = 16;
                cursor += 2;
            }
            if (cursor == end) return -1;
            lk_u64 parsed = 0;
            for (; cursor < end; ++cursor) {
                unsigned char c = data[cursor];
                lk_u32 digit = c >= '0' && c <= '9' ? c - '0' :
                    c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                    c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
                if (digit >= base) return -1;
                if (parsed > (~(lk_u64)0 - digit) / base) return -1;
                parsed = parsed * base + digit;
            }
            *value = parsed;
            found = 1;
        }
        at = end;
        if (at < length && data[at]) ++at;
    }
    return found ? 0 : -2;
}

/* Optional parameter with a kernel default when the token is absent. */
static int bootargs_default(const unsigned char *data, lk_u32 length, const char *key,
                            lk_u64 fallback, lk_u64 *value)
{
    int status = bootargs_number(data, length, key, value);
    if (status == -2) {
        *value = fallback;
        return 0;
    }
    return status;
}

static int is_power_of_two(lk_u64 value)
{
    return value && !(value & (value - 1));
}

/* 0: console window accepted; negative: refused (no write may follow). */
int lk_device_persistent_console(const struct lk_fdt *tree, struct lk_memory_range *range)
{
#ifdef LK_CHOPIN_QEMU_PSTORE_FAIL
    (void)tree; (void)range;
    return -2;   /* QEMU-only denied-bind scenario */
#endif
    if (!tree || !range) return -1;
    const unsigned char *bootargs;
    lk_u32 bootargs_length;
    if (lk_fdt_chosen_property(tree, "bootargs", &bootargs, &bootargs_length)) return -1;
    lk_u64 address, size, console, pmsg;
    if (bootargs_number(bootargs, bootargs_length, "ramoops.mem_address", &address) ||
        bootargs_number(bootargs, bootargs_length, "ramoops.mem_size", &size) ||
        bootargs_number(bootargs, bootargs_length, "ramoops.console_size", &console) ||
        bootargs_number(bootargs, bootargs_length, "ramoops.pmsg_size", &pmsg)) return -2;

    lk_u64 ftrace, record, ecc, mem_type;
    if (bootargs_default(bootargs, bootargs_length, "ramoops.ftrace_size",
                         RAMOOPS_DEFAULT_MEM_SIZE, &ftrace) ||
        bootargs_default(bootargs, bootargs_length, "ramoops.record_size",
                         RAMOOPS_DEFAULT_MEM_SIZE, &record) ||
        bootargs_default(bootargs, bootargs_length, "ramoops.ecc", 0, &ecc) ||
        bootargs_default(bootargs, bootargs_length, "ramoops.mem_type", 0, &mem_type)) return -2;

    /* The LK backend implements the plain (no ECC) persistent_ram layout, and a
     * non-zero mem_type changes the mapping. Both are refused explicitly. */
    if (ecc || mem_type) return -3;
    if (!address || !size || size > (1ULL << 30)) return -3;
    if (!is_power_of_two(record) || record < 64 || record > RAMOOPS_MAX_ZONE) return -3;
    if (!is_power_of_two(console) && console) return -3;
    if (console <= 12 || console > RAMOOPS_MAX_ZONE) return -3;
    if (ftrace > size || pmsg > size) return -3;
    lk_u64 overhead = console * 2 + ftrace + pmsg;
    if (overhead > size || overhead <= console) return -3;
    lk_u64 dump = size - overhead;
    if (!dump) return -3;
    lk_u64 count = dump / record;
    if (!count) return -3;
    lk_u64 zone_size = dump / count;
    if (!zone_size) return -3;
    lk_u64 used = count * zone_size;
    lk_u64 console_base = address + used;
    if (used > ~(lk_u64)0 - address) return -3;
    if ((console_base & 3) || console > ~(lk_u64)0 - console_base ||
        console_base + console > address + size) return -3;

    struct persistent_node state = {.address_cells = 2, .size_cells = 2};
    if (lk_fdt_visit(tree, persistent_visit, &state)) return -1;
    if (state.count != 1) return -2;
    if (!state.saved_nomap || !state.has_ranges) return -4;
    if (state.base != address || state.size != size) return -4;
    *range = (struct lk_memory_range){console_base, console};
    return 0;
}


/* PMSG zone policy: pmsg is the LAST zone in the downstream ramoops layout
 * (fs/pstore/ram.c: dump zones, console, bconsole, ftrace, pmsg).  Derive it
 * from the live bootargs plus the same reserved-memory validation as the
 * console zone; no address is hardcoded and no RAM is written here. */
int lk_device_persistent_pmsg(const struct lk_fdt *tree, struct lk_memory_range *range)
{
#ifdef LK_CHOPIN_QEMU_PMSG_FAIL
    (void)tree; (void)range; return -2;
#endif
    if (!tree || !range) return -1;
    const unsigned char *bootargs;
    lk_u32 bootargs_length;
    if (lk_fdt_chosen_property(tree, "bootargs", &bootargs, &bootargs_length)) return -1;
    lk_u64 address, size, pmsg, ftrace, record, ecc, mem_type;
    if (bootargs_number(bootargs, bootargs_length, "ramoops.mem_address", &address) ||
        bootargs_number(bootargs, bootargs_length, "ramoops.mem_size", &size) ||
        bootargs_number(bootargs, bootargs_length, "ramoops.pmsg_size", &pmsg)) return -2;
    if (bootargs_default(bootargs, bootargs_length, "ramoops.ftrace_size",
                         RAMOOPS_DEFAULT_MEM_SIZE, &ftrace) ||
        bootargs_default(bootargs, bootargs_length, "ramoops.record_size",
                         RAMOOPS_DEFAULT_MEM_SIZE, &record) ||
        bootargs_default(bootargs, bootargs_length, "ramoops.ecc", 0, &ecc) ||
        bootargs_default(bootargs, bootargs_length, "ramoops.mem_type", 0, &mem_type)) return -2;
    (void)ftrace; (void)record;
    if (ecc || mem_type) return -3;
    if (!address || !size || size > (1ULL << 30)) return -3;
    if (!pmsg || pmsg <= 12 || pmsg > RAMOOPS_MAX_ZONE || !is_power_of_two(pmsg)) return -3;
    if (pmsg > size) return -3;
    lk_u64 base = address + size - pmsg;
    if (base < address || (base & 3) || size > ~(lk_u64)0 - address) return -3;

    struct persistent_node state = {.address_cells = 2, .size_cells = 2};
    if (lk_fdt_visit(tree, persistent_visit, &state)) return -1;
    if (state.count != 1) return -2;
    if (!state.saved_nomap || !state.has_ranges) return -4;
    if (state.base != address || state.size != size) return -4;
    *range = (struct lk_memory_range){base, pmsg};
    return 0;
}

#endif
