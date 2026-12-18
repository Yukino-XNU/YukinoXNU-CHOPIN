#include <lk/xnu.h>
#include <lk/endian.h>
#include <lk/memory.h>

/* Wire layout: apple-oss-distributions/xnu xnu-8796.141.3,
 * EXTERNAL_HEADERS/mach-o/loader.h and osfmk/mach/arm/thread_status.h.
 * Read fields explicitly; unaligned input never becomes a C structure cast. */
static int fits(lk_u64 offset, lk_u64 size, lk_u64 limit)
{
    return offset <= limit && size <= limit - offset;
}

static int overlaps(lk_u64 a, lk_u64 as, lk_u64 b, lk_u64 bs)
{
    return as && bs && a < b + bs && b < a + as;
}

static int inspect(const unsigned char *data, lk_u64 size, struct lk_xnu_image *image)
{
    if (!data || size < 32 || size > LK_XNU_MAX_IMAGE) return LK_XNU_INVALID;
    if (lk_read_le32(data) != 0xfeedfacf || lk_read_le32(data + 4) != 0x0100000c ||
        lk_read_le32(data + 8) != 0) return LK_XNU_UNSUPPORTED;
    lk_u32 type = lk_read_le32(data + 12);
    if (type != 2 && type != 5) return LK_XNU_UNSUPPORTED; /* EXECUTE/PRELOAD */
    lk_u32 commands = lk_read_le32(data + 16), bytes = lk_read_le32(data + 20);
    if (!commands || commands > 1024 || bytes & 7 || !fits(32, bytes, size) ||
        lk_read_le32(data + 28)) return LK_XNU_INVALID;
    lk_u64 cursor = 32, end = 32ULL + bytes, lowest = ~(lk_u64)0, highest = 0;
    int entry_seen = 0;
    for (lk_u32 i = 0; i < commands; ++i) {
        if (!fits(cursor, 8, end)) return LK_XNU_INVALID;
        const unsigned char *cmd = data + cursor;
        lk_u32 kind = lk_read_le32(cmd), length = lk_read_le32(cmd + 4);
        if (length < 8 || (length & 7) || !fits(cursor, length, end)) return LK_XNU_INVALID;
        if (kind == 0x19) {
            if (length < 72) return LK_XNU_INVALID;
            lk_u32 sections = lk_read_le32(cmd + 64);
            if (sections > (length - 72) / 80 || length != 72ULL + sections * 80ULL)
                return LK_XNU_INVALID;
            struct lk_xnu_segment segment = {
                .address = lk_read_le64(cmd + 24), .size = lk_read_le64(cmd + 32),
                .file_offset = lk_read_le64(cmd + 40), .file_size = lk_read_le64(cmd + 48),
                .protection = lk_read_le32(cmd + 60),
            };
            lk_u32 maxprot = lk_read_le32(cmd + 56), flags = lk_read_le32(cmd + 68);
            memcpy(segment.name, cmd + 8, sizeof(segment.name));
            if ((maxprot | segment.protection) & ~7U || (segment.protection & ~maxprot) ||
                segment.file_size > segment.size ||
                !fits(segment.file_offset, segment.file_size, size) ||
                !fits(segment.address, segment.size, ~(lk_u64)0)) return LK_XNU_INVALID;
            /* SG_HIGHVM/encrypted segments cannot be treated as ordinary copies. */
            if (flags & ~0x14U) return LK_XNU_UNSUPPORTED;
            for (lk_u32 j = 0; j < sections; ++j) {
                const unsigned char *section = cmd + 72 + j * 80;
                lk_u64 address = lk_read_le64(section + 32), extent = lk_read_le64(section + 40);
                if (address < segment.address || !fits(address - segment.address, extent, segment.size))
                    return LK_XNU_INVALID;
                if (lk_read_le32(section + 60)) return LK_XNU_UNSUPPORTED; /* nreloc */
            }
            if (segment.size && segment.protection) {
                if (image->count == LK_XNU_MAX_SEGMENTS) return LK_XNU_UNSUPPORTED;
                for (lk_u32 j = 0; j < image->count; ++j) {
                    const struct lk_xnu_segment *old = &image->segments[j];
                    if (overlaps(segment.address, segment.size, old->address, old->size) ||
                        overlaps(segment.file_offset, segment.file_size, old->file_offset, old->file_size))
                        return LK_XNU_INVALID;
                }
                image->segments[image->count++] = segment;
                if (segment.address < lowest) lowest = segment.address;
                if (segment.address + segment.size > highest) highest = segment.address + segment.size;
            } else if (segment.file_size) return LK_XNU_UNSUPPORTED;
        } else if (kind == 5) {
            if (entry_seen++ || length != 288 || lk_read_le32(cmd + 8) != 6 ||
                lk_read_le32(cmd + 12) != 68) return LK_XNU_INVALID;
            image->entry = lk_read_le64(cmd + 272);
        } else if (kind == 2) { /* LC_SYMTAB */
            if (length != 24 || !fits(lk_read_le32(cmd + 8), (lk_u64)lk_read_le32(cmd + 12) * 16, size) ||
                !fits(lk_read_le32(cmd + 16), lk_read_le32(cmd + 20), size)) return LK_XNU_INVALID;
        } else if (kind == 0xb) { /* LC_DYSYMTAB */
            if (length != 80) return LK_XNU_INVALID;
            if (lk_read_le32(cmd + 28) || lk_read_le32(cmd + 68) || lk_read_le32(cmd + 76))
                return LK_XNU_UNSUPPORTED;
        } else if (kind == 0x1d || kind == 0x26 || kind == 0x29 || kind == 0x80000033) {
            if (length != 16 || !fits(lk_read_le32(cmd + 8), lk_read_le32(cmd + 12), size))
                return LK_XNU_INVALID;
        } else if (kind == 0x1b) {
            if (length != 24) return LK_XNU_INVALID;
        } else if (kind == 0x2a) {
            if (length != 16) return LK_XNU_INVALID;
        } else if (kind == 0x24 || kind == 0x25 || kind == 0x2f || kind == 0x30) {
            if (length != 16) return LK_XNU_INVALID;
        } else if (kind == 0x32) {
            if (length < 24 || length != 24ULL + (lk_u64)lk_read_le32(cmd + 20) * 8)
                return LK_XNU_INVALID;
        } else {
            /* Reject fixups, dyld bindings, filesets, encrypted/compressed
             * containers and unknown execution requirements. Never jump with
             * raw chained pointers still in the image. */
            return LK_XNU_UNSUPPORTED;
        }
        cursor += length;
    }
    if (cursor != end || !entry_seen || !image->count || (image->entry & 3)) return LK_XNU_INVALID;
    image->virtual_base = lowest & ~(LK_XNU_BASE_ALIGN - 1);
    if (highest - image->virtual_base > LK_XNU_MAX_IMAGE - (LK_XNU_PAGE_SIZE - 1)) return LK_XNU_INVALID;
    image->size = (highest - image->virtual_base + LK_XNU_PAGE_SIZE - 1) & ~(LK_XNU_PAGE_SIZE - 1);
    for (lk_u32 i = 0; i < image->count; ++i) {
        const struct lk_xnu_segment *segment = &image->segments[i];
        if ((segment->protection & 4) && image->entry >= segment->address &&
            fits(image->entry - segment->address, 4, segment->file_size)) return LK_XNU_OK;
    }
    return LK_XNU_INVALID;
}

int lk_xnu_inspect(const void *source, lk_u64 size, struct lk_xnu_image *image)
{
    if (!image) return LK_XNU_INVALID;
    memset(image, 0, sizeof(*image));
    int status = inspect(source, size, image);
    if (status) memset(image, 0, sizeof(*image));
    return status;
}

int lk_xnu_load_with_tail(const void *source, lk_u64 source_size, struct lk_memory_map *map,
                           lk_u64 physical_base, lk_u64 tail_size, struct lk_xnu_boot *boot)
{
    if (!boot) return LK_XNU_INVALID;
    *boot = (struct lk_xnu_boot){.status = LK_XNU_INVALID};
    struct lk_memory_range input = {(lk_uptr)source, source_size};
    if (!map || !source || !source_size || source_size > ~(lk_u64)0 - input.base ||
        map->reserved_count > LK_MEMORY_MAX_RESERVED || map->bank_count > LK_MEMORY_MAX_BANKS)
        return LK_XNU_INVALID;
    int in_ram = 0, reserved = 0;
    for (lk_u32 i = 0; i < map->bank_count; ++i)
        if (lk_memory_range_contains(&map->banks[i], &input)) in_ram = 1;
    for (lk_u32 i = 0; i < map->reserved_count; ++i)
        if (lk_memory_range_contains(&map->reserved[i], &input)) reserved = 1;
    if (!in_ram || !reserved) return LK_XNU_INVALID;
    struct lk_xnu_image image;
    int status = lk_xnu_inspect(source, source_size, &image);
    if (status) return boot->status = status;
    if ((tail_size & (LK_XNU_PAGE_SIZE - 1)) || tail_size > 129ULL * 1024 * 1024 ||
        tail_size > ~(lk_u64)0 - image.size) return LK_XNU_INVALID;
    struct lk_memory_range output = {physical_base, image.size + tail_size};
    if (!physical_base || (physical_base & (LK_XNU_BASE_ALIGN - 1)) ||
        !lk_memory_range_contains(&(struct lk_memory_range){0, ~(lk_u64)0}, &output) ||
        overlaps(input.base, input.size, output.base, output.size)) return LK_XNU_INVALID;
    if (lk_memory_claim(map, output)) return boot->status = LK_XNU_NO_MEMORY;
    unsigned char *destination = (void *)(lk_uptr)physical_base;
    memset(destination, 0, output.size);
    for (lk_u32 i = 0; i < image.count; ++i) {
        const struct lk_xnu_segment *segment = &image.segments[i];
        memcpy(destination + (segment->address - image.virtual_base),
               (const unsigned char *)source + segment->file_offset, segment->file_size);
    }
    boot->physical_base = physical_base;
    boot->size = image.size;
    boot->entry = physical_base + (image.entry - image.virtual_base);
    boot->virtual_base = image.virtual_base;
    boot->allocation_size = output.size;
    boot->status = LK_XNU_OK;
    return LK_XNU_OK;
}

int lk_xnu_load(const void *source, lk_u64 source_size, struct lk_memory_map *map,
                 lk_u64 physical_base, struct lk_xnu_boot *boot)
{
    return lk_xnu_load_with_tail(source, source_size, map, physical_base, 0, boot);
}
