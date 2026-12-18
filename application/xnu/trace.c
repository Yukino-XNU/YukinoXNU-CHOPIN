#include <lk/xnu_trace.h>
#include <lk/endian.h>
#include <lk/memory.h>

_Static_assert(LK_XNU_TRACE_SIZE == LK_XNU_TRACE_HEADER + LK_XNU_TRACE_MAX * 16, "trace layout");
static void put64(unsigned char *p, lk_u64 v)
{
    for (unsigned i = 0; i < 8; ++i) p[i] = (unsigned char)(v >> (i * 8));
}
int lk_xnu_trace_build(void *output, const struct lk_xnu_trace_config *c,
                        const struct lk_memory_map *map, struct lk_memory_range kernel, lk_u64 stack)
{
    if (!output) return -1;
    unsigned char data[LK_XNU_TRACE_SIZE] = {0};
    memset(output, 0, sizeof(data));
    if (!c || !map || c->physical_only<0 || c->physical_only>1 ||
        c->framebuffer_ram<0 || c->framebuffer_ram>1 ||
        (c->physical_only && c->framebuffer_ram) ||
        !c->callback || (c->callback & 3) || (stack & 15) || stack < 16384 ||
        map->bank_count > LK_MEMORY_MAX_BANKS || map->reserved_count > LK_MEMORY_MAX_RESERVED ||
        !kernel.size || kernel.size > ~(lk_u64)0 - kernel.base ||
        !lk_memory_range_contains(&c->code, &(struct lk_memory_range){c->callback, 4}) ||
        !lk_memory_range_contains(&kernel, &(struct lk_memory_range){stack - 16384, 16384})) return -1;
    int stack_owned = 0;
    for (lk_u32 i = 0; i < map->reserved_count; ++i)
        if (lk_memory_range_contains(&map->reserved[i], &(struct lk_memory_range){stack-16384,16384})) stack_owned=1;
    if (!stack_owned) return -1;
    struct lk_memory_range aperture=kernel;
    if(c->framebuffer_ram){
        aperture=c->aperture;
        if(!lk_memory_range_contains(&aperture,&kernel) ||
           !lk_memory_range_contains(&aperture,&c->framebuffer))return -1;
    }
    const struct lk_memory_range ranges[] = {c->code, c->framebuffer, c->io};
    lk_u64 blocks[3];
    for (unsigned n = 0; n < 3; ++n) {
        blocks[n] = ranges[n].base & ~(LK_XNU_TRACE_BLOCK - 1ULL);
        struct lk_memory_range block = {blocks[n], LK_XNU_TRACE_BLOCK};
        if (!ranges[n].base || !lk_memory_range_contains(&block, &ranges[n]) ||
            (!c->physical_only && !(c->framebuffer_ram && n==1) &&
             blocks[n] < aperture.base + aperture.size &&
             aperture.base < blocks[n] + LK_XNU_TRACE_BLOCK) ||
            (c->physical_only && ranges[n].base < kernel.base + kernel.size &&
             kernel.base < ranges[n].base + ranges[n].size) ||
            (c->framebuffer_ram && ranges[n].base < kernel.base + kernel.size &&
             kernel.base < ranges[n].base + ranges[n].size)) return -1;
        for (unsigned i = 0; i < n; ++i) if (blocks[i] == blocks[n]) return -1;
        if (n < 2) {
            int ram = 0, reserved = 0;
            for (lk_u32 i = 0; i < map->bank_count; ++i)
                if (lk_memory_range_contains(&map->banks[i], &ranges[n])) ram = 1;
            for (lk_u32 i = 0; i < map->reserved_count; ++i)
                if (lk_memory_range_contains(&map->reserved[i], &ranges[n])) reserved = 1;
            if (!ram || !reserved) return -1;
        }
        put64(data + LK_XNU_TRACE_HEADER + n * 16, blocks[n]);
        put64(data + LK_XNU_TRACE_HEADER + n * 16 + 8,
              c->framebuffer_ram && n==1 ? 3:n); /* 3: verify/reuse RAM, never write a TTE. */
    }
    put64(data, LK_XNU_TRACE_MAGIC); put64(data + 8, c->callback);
    put64(data + 16, stack); put64(data + 32, 3);
    if(c->physical_only){put64(data+24,LK_XNU_TRACE_PHYSICAL);put64(data+32,0);}
    memcpy(output, data, sizeof(data));
    return 0;
}
