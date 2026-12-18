#include <lk/endian.h>
#include <lk/simplefb.h>
#include <lk/memory.h>

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int string(const unsigned char *value, lk_u32 length, const char *wanted)
{
    lk_u32 i = 0;
    while (i < length && wanted[i] && value[i] == (unsigned char)wanted[i]) ++i;
    return i + 1 == length && !wanted[i] && !value[i];
}

static int compatible(const unsigned char *value, lk_u32 length)
{
    int found = 0;
    for (lk_u32 at = 0; at < length;) {
        lk_u32 end = at;
        while (end < length && value[end]) ++end;
        if (end == length || end == at) return -1;
        if (string(value + at, end - at + 1, "simple-framebuffer")) found = 1;
        at = end + 1;
    }
    return found;
}

struct property { const unsigned char *value; lk_u32 size; };
enum { COMPATIBLE, STATUS, REG, WIDTH, HEIGHT, STRIDE, FORMAT, MEMORY_REGION, FIELDS };
static const char names[FIELDS][16] = {
    "compatible", "status", "reg", "width", "height", "stride", "format", "memory-region",
};

struct query {
    struct lk_framebuffer result;
    struct property properties[FIELDS];
    lk_u32 address_cells, size_cells, cells_seen;
    int chosen, named, duplicate, translated, found, matched;
};

static lk_u64 cells(const unsigned char *p, lk_u32 count)
{
    return count == 2 ? ((lk_u64)lk_read_be32(p) << 32) | lk_read_be32(p + 4) : lk_read_be32(p);
}

static int finish(struct query *query)
{
    struct property *p = query->properties;
    if (!p[COMPATIBLE].value || !query->matched) return 0;
    if (query->duplicate) return -1;
    int match = compatible(p[COMPATIBLE].value, p[COMPATIBLE].size);
    if (match <= 0) return match;
    if (p[STATUS].value && !string(p[STATUS].value, p[STATUS].size, "okay") &&
        !string(p[STATUS].value, p[STATUS].size, "ok")) return 0;
    if (query->duplicate || !query->named) return -1;
    if (query->found || query->translated || p[MEMORY_REGION].value ||
        query->address_cells < 1 || query->address_cells > 2 ||
        query->size_cells < 1 || query->size_cells > 2) return -3;
    for (lk_u32 i = REG; i <= FORMAT; ++i) if (!p[i].value) return -1;
    if (p[REG].size != (query->address_cells + query->size_cells) * 4 ||
        p[WIDTH].size != 4 || p[HEIGHT].size != 4 || p[STRIDE].size != 4) return -1;
    struct lk_framebuffer result = {
        .base = cells(p[REG].value, query->address_cells),
        .size = cells(p[REG].value + query->address_cells * 4, query->size_cells),
        .width = lk_read_be32(p[WIDTH].value), .height = lk_read_be32(p[HEIGHT].value),
        .stride = lk_read_be32(p[STRIDE].value),
    };
    static const char formats[][9] = {
        "x8r8g8b8", "a8r8g8b8", "x8b8g8r8", "a8b8g8r8", "r5g6b5",
        "r8g8b8a8", "b8g8r8a8",
    };
    for (lk_u32 i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i) {
        if (string(p[FORMAT].value, p[FORMAT].size, formats[i])) result.format = i + 1;
    }
    if (!result.format) return -3;
    if (lk_simplefb_validate(&result)) return -1;
    query->result = result;
    query->found = 1;
    return 0;
}

static int visit(const struct lk_fdt_event *event, void *context)
{
    struct query *query = context;
    if (event->type == LK_FDT_NODE_BEGIN && event->depth == 1) {
        query->chosen = equal(event->name, "chosen");
    } else if (event->type == LK_FDT_PROPERTY && event->depth == 1 && query->chosen) {
        int address = equal(event->name, "#address-cells");
        if (address || equal(event->name, "#size-cells")) {
            lk_u32 bit = address ? 1 : 2;
            if ((query->cells_seen & bit) || event->size != 4) return -1;
            query->cells_seen |= bit;
            if (address) query->address_cells = lk_read_be32(event->value);
            else query->size_cells = lk_read_be32(event->value);
        } else if (equal(event->name, "ranges") && event->size) {
            query->translated = 1;
        }
    } else if (event->depth == 2 && query->chosen) {
        if (event->type == LK_FDT_NODE_BEGIN) {
            memset(query->properties, 0, sizeof(query->properties));
            query->duplicate = 0;
            query->matched = 0;
            query->named = 1;
            const char prefix[] = "framebuffer@";
            for (lk_u32 i = 0; i < sizeof(prefix) - 1; ++i) {
                if (i >= event->size || event->name[i] != prefix[i]) query->named = 0;
            }
            if (event->size <= sizeof(prefix) - 1) query->named = 0;
        } else if (event->type == LK_FDT_PROPERTY) {
            for (lk_u32 i = 0; i < FIELDS; ++i) if (equal(event->name, names[i])) {
                if (query->properties[i].value) query->duplicate = 1;
                query->properties[i] = (struct property){event->value, event->size};
                if (i == COMPATIBLE && compatible(event->value, event->size) != 0) query->matched = 1;
            }
        } else if (event->type == LK_FDT_NODE_END) {
            return finish(query);
        }
    }
    return 0;
}

int lk_simplefb_from_fdt(const struct lk_fdt *tree, struct lk_framebuffer *framebuffer)
{
    if (!tree || !framebuffer) return -1;
    struct query query = {.address_cells = 2, .size_cells = 1};
    int status = lk_fdt_visit(tree, visit, &query);
    if (status) return status;
    if (!query.found) return -2;
    *framebuffer = query.result;
    return 0;
}
