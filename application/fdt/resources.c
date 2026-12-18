#include <lk/endian.h>
#include <lk/fdt.h>
#include <lk/memory_map.h>

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static lk_u64 cells(const unsigned char *p, lk_u32 count)
{
    lk_u64 value = 0;
    for (lk_u32 i = 0; i < count; ++i) value = (value << 32) | lk_read_be32(p + i * 4);
    return value;
}

struct resource_query {
    const char *compatible;
    lk_u64 first_address;
    const unsigned char *reg, *selected;
    lk_u32 length, selected_length, seen, address_cells, size_cells;
    int matched, enabled;
};

static int collect(const struct lk_fdt_event *event, void *context)
{
    struct resource_query *q = context;
    if (!event->depth && event->type == LK_FDT_PROPERTY) {
        lk_u32 *count = equal(event->name, "#address-cells") ? &q->address_cells :
                        equal(event->name, "#size-cells") ? &q->size_cells : 0;
        if (count) {
            if (*count || event->size != 4) return -1;
            lk_u64 value = cells(event->value, 1);
            if (value != 1 && value != 2) return -1;
            *count = (lk_u32)value;
        }
    }
    if (event->depth != 1) return 0;
    if (event->type == LK_FDT_NODE_BEGIN) {
        q->reg = 0; q->length = q->seen = 0;
        q->matched = 0; q->enabled = 1;
    } else if (event->type == LK_FDT_PROPERTY) {
        lk_u32 bit = equal(event->name, "reg") ? 1 : equal(event->name, "compatible") ? 2 :
                     equal(event->name, "status") ? 4 : 0;
        if (!bit) return 0;
        if (q->seen & bit) return -1;
        q->seen |= bit;
        if (bit == 1) { q->reg = event->value; q->length = event->size; }
        else if (bit == 4) {
            q->enabled = (event->size == 5 && equal((const char *)event->value, "okay")) ||
                         (event->size == 3 && equal((const char *)event->value, "ok"));
        } else {
            for (lk_u32 at = 0; at < event->size;) {
                lk_u32 end = at;
                while (end < event->size && event->value[end]) ++end;
                if (end == at || end == event->size) return -1;
                if (equal((const char *)event->value + at, q->compatible)) q->matched = 1;
                at = end + 1;
            }
        }
    } else if (event->type == LK_FDT_NODE_END && q->enabled && q->matched) {
        lk_u32 stride = (q->address_cells + q->size_cells) * 4;
        if (!q->address_cells || !q->size_cells || !q->reg || !q->length ||
            q->length % stride) return -1;
        if (cells(q->reg, q->address_cells) != q->first_address) return 0;
        if (q->selected) return -1;
        q->selected = q->reg; q->selected_length = q->length;
    }
    return 0;
}

struct batch_query {
    struct resource_query queries[8];
    lk_u32 count;
};

static int collect_batch(const struct lk_fdt_event *event, void *context)
{
    struct batch_query *batch = context;
    if (event->depth > 1) return 0;
    for (lk_u32 i = 0; i < batch->count; ++i)
        if (collect(event, &batch->queries[i])) return -1;
    return 0;
}

/* Identity simple-bus windows need no address translation. Never treat an
 * absent/nonempty ranges property as an identity map. */
struct bus_query {
    struct batch_query batch;
    const char *name;
    unsigned seen, properties;
    int inside;
};
static int collect_bus(const struct lk_fdt_event *e, void *context)
{
    struct bus_query *q=context;
    if (e->depth==1 && e->type==LK_FDT_NODE_BEGIN) {
        q->inside=equal(e->name,q->name);
        if (q->inside && q->seen++) return -1;
    }
    if (!q->inside || e->depth<1 || e->depth>2) return 0;
    if (e->depth==1 && e->type==LK_FDT_PROPERTY) {
        unsigned bit=equal(e->name,"ranges") ? 1:equal(e->name,"compatible") ? 2:
                     equal(e->name,"status") ? 4:0;
        if (bit && (q->properties&bit)) return -1;
        q->properties|=bit;
        if (bit==1 && e->size) return -1;
        if (bit==2 && (e->size!=11 || !equal((const char *)e->value,"simple-bus"))) return -1;
        if (bit==4 && !((e->size==5 && equal((const char *)e->value,"okay")) ||
                       (e->size==3 && equal((const char *)e->value,"ok")))) return -1;
    }
    struct lk_fdt_event child=*e; --child.depth;
    int error=collect_batch(&child,&q->batch);
    if (e->depth==1 && e->type==LK_FDT_NODE_END) q->inside=0;
    return error;
}
static int resources_many(const struct lk_fdt *tree, const char *bus,
                          struct lk_fdt_resource_request *requests, lk_u32 count)
{
    if (!requests || !count || count > 8) return -1;
    struct bus_query q={.batch.count=count,.name=bus};
    struct batch_query *batch=&q.batch;
    for (lk_u32 i = 0; i < count; ++i) {
        requests[i].count = 0; requests[i].status = -1;
    }
    if (!tree) return -1;
    for (lk_u32 i = 0; i < count; ++i) {
        struct lk_fdt_resource_request *r = &requests[i];
        if (!r->compatible || !*r->compatible || !r->ranges || !r->capacity) return -1;
        batch->queries[i].compatible = r->compatible;
        batch->queries[i].first_address = r->first_address;
    }
    if (lk_fdt_visit(tree, bus ? collect_bus:collect_batch, bus ? (void *)&q:(void *)batch)) return -1;
    if (bus && (q.seen!=1 || (q.properties&3)!=3)) return -1;
    /* Validate all results before writing any caller-owned range array. */
    for (lk_u32 i = 0; i < count; ++i) {
        const struct resource_query *q = &batch->queries[i];
        if (!q->address_cells || !q->size_cells) return -1;
        if (!q->selected) continue;
        lk_u32 stride = (q->address_cells + q->size_cells) * 4;
        if (q->selected_length / stride > requests[i].capacity) return -1;
        for (lk_u32 at = 0; at < q->selected_length; at += stride) {
            lk_u64 base = cells(q->selected + at, q->address_cells);
            lk_u64 size = cells(q->selected + at + q->address_cells * 4, q->size_cells);
            if (!size || size > ~(lk_u64)0 - base) return -1;
        }
    }
    for (lk_u32 i = 0; i < count; ++i) {
        const struct resource_query *q = &batch->queries[i];
        requests[i].status = q->selected ? 0 : -2;
        if (!q->selected) continue;
        lk_u32 stride = (q->address_cells + q->size_cells) * 4;
        requests[i].count = q->selected_length / stride;
        for (lk_u32 at = 0; at < requests[i].count; ++at) {
            const unsigned char *p = q->selected + at * stride;
            requests[i].ranges[at] = (struct lk_memory_range){cells(p, q->address_cells),
                                                        cells(p + q->address_cells * 4, q->size_cells)};
        }
    }
    return 0;
}

int lk_fdt_root_resources_many(const struct lk_fdt *tree,
                               struct lk_fdt_resource_request *requests, lk_u32 count)
{
    return resources_many(tree,0,requests,count);
}
int lk_fdt_identity_bus_resources(const struct lk_fdt *tree, const char *bus,
                               struct lk_fdt_resource_request *request)
{
    if (!bus || !*bus || !request) return -1;
    return resources_many(tree,bus,request,1) ? -1:request->status;
}

int lk_fdt_root_resources(const struct lk_fdt *tree, const char *compatible,
                          lk_u64 first_address, struct lk_memory_range *ranges,
                          lk_u32 capacity, lk_u32 *count)
{
    if (count) *count = 0;
    if (!count) return -1;
    struct lk_fdt_resource_request request = {.compatible = compatible, .first_address = first_address,
                                             .ranges = ranges, .capacity = capacity};
    if (lk_fdt_root_resources_many(tree, &request, 1)) return -1;
    *count = request.count;
    return request.status;
}
