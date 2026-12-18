#include <lk/memory_map.h>

int lk_memory_add_range(struct lk_memory_range *ranges, lk_u32 *count, lk_u32 capacity,
               lk_u64 base, lk_u64 size)
{
    if (!ranges || !count || *count > capacity) return -1;
    if (!size) return 0;
    if (size > ~(lk_u64)0 - base || *count == capacity) return -1;
    ranges[(*count)++] = (struct lk_memory_range){base, size};
    return 0;
}

static void normalize(struct lk_memory_range *ranges, lk_u32 *count)
{
    for (lk_u32 i = 1; i < *count; ++i) {
        struct lk_memory_range value = ranges[i];
        lk_u32 j = i;
        while (j && ranges[j - 1].base > value.base) {
            ranges[j] = ranges[j - 1];
            --j;
        }
        ranges[j] = value;
    }
    lk_u32 kept = 0;
    for (lk_u32 i = 0; i < *count; ++i) {
        if (kept && ranges[i].base <= ranges[kept - 1].base + ranges[kept - 1].size) {
            lk_u64 end = ranges[i].base + ranges[i].size;
            lk_u64 old_end = ranges[kept - 1].base + ranges[kept - 1].size;
            if (end > old_end) ranges[kept - 1].size = end - ranges[kept - 1].base;
        } else {
            ranges[kept++] = ranges[i];
        }
    }
    *count = kept;
}

int lk_memory_finalize(struct lk_memory_map *map)
{
    if (!map) return -1;
    map->usable_count = 0;
    map->total_ram = map->total_usable = 0;
    if (map->bank_count > LK_MEMORY_MAX_BANKS ||
        map->reserved_count > LK_MEMORY_MAX_RESERVED) return -1;
    for (lk_u32 i = 0; i < map->bank_count; ++i) {
        if (!map->banks[i].size || map->banks[i].size > ~(lk_u64)0 - map->banks[i].base) return -1;
    }
    for (lk_u32 i = 0; i < map->reserved_count; ++i) {
        if (!map->reserved[i].size || map->reserved[i].size > ~(lk_u64)0 - map->reserved[i].base) return -1;
    }
    normalize(map->banks, &map->bank_count);
    normalize(map->reserved, &map->reserved_count);
    for (lk_u32 i = 0; i < map->bank_count; ++i) {
        lk_u64 cursor = map->banks[i].base, end = cursor + map->banks[i].size;
        map->total_ram += map->banks[i].size;
        for (lk_u32 j = 0; j < map->reserved_count && cursor < end; ++j) {
            struct lk_memory_range reserved = map->reserved[j];
            lk_u64 reserved_end = reserved.base + reserved.size;
            if (reserved_end <= cursor) continue;
            if (reserved.base >= end) break;
            if (reserved.base > cursor &&
                lk_memory_add_range(map->usable, &map->usable_count, LK_MEMORY_MAX_USABLE,
                    cursor, reserved.base - cursor)) goto failed;
            if (reserved_end > cursor) cursor = reserved_end < end ? reserved_end : end;
        }
        if (cursor < end && lk_memory_add_range(map->usable, &map->usable_count, LK_MEMORY_MAX_USABLE,
                                cursor, end - cursor)) goto failed;
    }
    for (lk_u32 i = 0; i < map->usable_count; ++i) map->total_usable += map->usable[i].size;
    return 0;
failed:
    map->usable_count = 0;
    return -1;
}

int lk_memory_find(const struct lk_memory_map *map, lk_u64 size, lk_u64 alignment,
                   lk_u64 minimum, lk_u64 maximum, lk_u64 *base)
{
    if (!map || !base || !size || !alignment || (alignment & (alignment - 1)) ||
        minimum >= maximum || map->usable_count > LK_MEMORY_MAX_USABLE) return -1;
    for (lk_u32 i = 0; i < map->usable_count; ++i) {
        lk_u64 start = map->usable[i].base, end;
        if (map->usable[i].size > ~(lk_u64)0 - start) return -1;
        end = start + map->usable[i].size;
        if (start < minimum) start = minimum;
        if (end > maximum) end = maximum;
        if (start >= end || alignment - 1 > ~(lk_u64)0 - start) continue;
        start = (start + alignment - 1) & ~(alignment - 1);
        if (start < end && size <= end - start) {
            *base = start;
            return 0;
        }
    }
    return -2;
}

int lk_memory_claim(struct lk_memory_map *map, struct lk_memory_range range)
{
    if (!map || !range.size || range.size > ~(lk_u64)0 - range.base ||
        map->usable_count > LK_MEMORY_MAX_USABLE || map->bank_count > LK_MEMORY_MAX_BANKS ||
        map->reserved_count >= LK_MEMORY_MAX_RESERVED || map->total_usable < range.size) return -1;
    int bank = 0;
    for (lk_u32 i = 0; i < map->bank_count; ++i)
        if (lk_memory_range_contains(&map->banks[i], &range)) bank = 1;
    if (!bank) return -1;
    lk_u64 end = range.base + range.size;
    for (lk_u32 i = 0; i < map->reserved_count; ++i) {
        struct lk_memory_range r = map->reserved[i];
        if (!r.size || r.size > ~(lk_u64)0 - r.base ||
            (r.base < end && range.base < r.base + r.size)) return -1;
    }
    for (lk_u32 i = 0; i < map->usable_count; ++i) {
        struct lk_memory_range old = map->usable[i];
        if (!lk_memory_range_contains(&old, &range)) continue;
        lk_u64 left = range.base - old.base, right = old.base + old.size - end;
        if (left && right) {
            if (map->usable_count == LK_MEMORY_MAX_USABLE) return -1;
            for (lk_u32 j = map->usable_count; j > i + 1; --j) map->usable[j] = map->usable[j - 1];
            map->usable[i] = (struct lk_memory_range){old.base, left};
            map->usable[i + 1] = (struct lk_memory_range){end, right};
            ++map->usable_count;
        } else if (left || right) {
            map->usable[i] = left ? (struct lk_memory_range){old.base, left} :
                                   (struct lk_memory_range){end, right};
        } else {
            for (lk_u32 j = i + 1; j < map->usable_count; ++j) map->usable[j - 1] = map->usable[j];
            --map->usable_count;
        }
        map->reserved[map->reserved_count++] = range;
        map->total_usable -= range.size;
        return 0;
    }
    return -1;
}
