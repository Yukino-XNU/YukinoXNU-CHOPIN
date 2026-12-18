#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <lk/device.h>

static unsigned char structure[4096], strings[2048], blob[8192];
static unsigned int used, strings_used;

static void write32(unsigned char *p, lk_u32 value)
{
    p[0] = value >> 24; p[1] = value >> 16; p[2] = value >> 8; p[3] = value;
}

static void emit(lk_u32 value)
{
    assert(used + 4 <= sizeof(structure));
    write32(structure + used, value); used += 4;
}

static void begin(const char *name)
{
    emit(1);
    unsigned int size = (unsigned int)strlen(name) + 1;
    assert(used + size + 3 < sizeof(structure));
    memcpy(structure + used, name, size);
    used = (used + size + 3) & ~3U;
}

static void prop(const char *name, const void *value, unsigned int size)
{
    unsigned int name_size = (unsigned int)strlen(name) + 1;
    assert(strings_used + name_size < sizeof(strings));
    emit(3); emit(size); emit(strings_used);
    memcpy(strings + strings_used, name, name_size); strings_used += name_size;
    assert(used + size + 3 < sizeof(structure));
    if (size) memcpy(structure + used, value, size);
    used = (used + size + 3) & ~3U;
}

static void number(const char *name, lk_u32 value)
{
    unsigned char bytes[4]; write32(bytes, value); prop(name, bytes, 4);
}

static void reg(const char *name, lk_u32 width, lk_u64 base, lk_u64 size)
{
    unsigned char bytes[16];
    if (width == 2) {
        write32(bytes, base >> 32); write32(bytes + 4, base);
        write32(bytes + 8, size >> 32); write32(bytes + 12, size);
    } else {
        write32(bytes, base); write32(bytes + 4, size);
    }
    prop(name, bytes, width * 8);
}

enum { DYNAMIC = 1, UNBOUNDED = 2, TRANSLATED = 4, WRONG_CELLS = 8,
       DUPLICATE = 16, OVERFLOW = 32, DISABLED = 64 };

static unsigned int fixture(unsigned int width, lk_u64 bias, unsigned int flags)
{
    used = strings_used = 0;
    memset(structure, 0, sizeof(structure)); memset(strings, 0, sizeof(strings));
    memset(blob, 0, sizeof(blob));
    begin(""); number("#address-cells", width); number("#size-cells", width);
    if (flags & DUPLICATE) number("#address-cells", width);
    begin("memory@1000"); prop("device_type", "memory", 7);
    reg("reg", width, flags & OVERFLOW ? ~(lk_u64)15 : bias + 0x1000, 0x9000);
    emit(2);
    if (flags & DISABLED) {
        begin("memory@10000"); prop("device_type", "memory", 7);
        prop("status", "disabled", 9); reg("reg", width, bias + 0x10000, 0x10000); emit(2);
    }
    begin("reserved-memory"); number("#address-cells", flags & WRONG_CELLS ? 1 : width);
    number("#size-cells", width);
    if (flags & TRANSLATED) number("ranges", 1); else prop("ranges", NULL, 0);
    begin("firmware@3000"); reg("reg", width, bias + 0x3000, 0x2000);
    prop("no-map", NULL, 0); emit(2);
    if (flags & DYNAMIC) {
        begin("dynamic");
        if (width == 2) {
            unsigned char size[8] = {0, 0, 0, 0, 0, 0, 0x10, 0}; prop("size", size, 8);
        } else number("size", 0x1000);
        if (!(flags & UNBOUNDED)) reg("alloc-ranges", width, bias + 0x7000, 0x3000);
        emit(2);
    }
    emit(2); emit(2); emit(9);
    unsigned int structure_offset = 72, strings_offset = structure_offset + used;
    write32(blob, 0xd00dfeed); write32(blob + 4, strings_offset + strings_used);
    write32(blob + 8, structure_offset); write32(blob + 12, strings_offset);
    write32(blob + 16, 40); write32(blob + 20, 17); write32(blob + 24, 16);
    write32(blob + 32, strings_used); write32(blob + 36, used);
    write32(blob + 40, bias >> 32); write32(blob + 44, bias + 0x2000);
    write32(blob + 52, 0x1000);
    memcpy(blob + structure_offset, structure, used);
    memcpy(blob + strings_offset, strings, strings_used);
    return strings_offset + strings_used;
}

static void exercise(unsigned int width, lk_u64 bias)
{
    struct lk_fdt tree;
    struct lk_memory_map map;
    struct lk_memory_range extra[] = {{bias + 0x6000, 0x1000}, {bias + 0x3800, 0x100}};
    unsigned int size = fixture(width, bias, DISABLED);
    assert(lk_fdt_open(blob, size, &tree) == 0);
    assert(lk_device_memory_discover(&tree, extra, 2, &map) == 0);
    assert(map.bank_count == 1 && map.reserved_count == 2 && map.usable_count == 3);
    assert(map.total_ram == 0x9000 && map.total_usable == 0x5000);
    assert(map.usable[0].base == bias + 0x1000 && map.usable[0].size == 0x1000);
    assert(map.usable[1].base == bias + 0x5000 && map.usable[1].size == 0x1000);
    assert(map.usable[2].base == bias + 0x7000 && map.usable[2].size == 0x3000);
    lk_u64 selected = 0xdead;
    assert(lk_memory_find(&map, 0x2000, 0x2000, 0, ~(lk_u64)0, &selected) == 0);
    assert(selected == bias + 0x8000);
    selected = 0xdead;
    assert(lk_memory_find(&map, 0x2000, 0x1000, bias + 0x9000, bias + 0xa000, &selected) == -2);
    assert(selected == 0xdead);
    assert(lk_memory_find(&map, 1, 3, 0, ~(lk_u64)0, &selected) == -1);
    assert(lk_memory_find(&map, 0, 1, 0, ~(lk_u64)0, &selected) == -1);
    size = fixture(width, bias, DYNAMIC);
    assert(lk_fdt_open(blob, size, &tree) == 0);
    assert(lk_device_memory_discover(&tree, extra, 2, &map) == 0);
    assert(map.dynamic_count == 1 && map.total_usable == 0x5000);
    size = fixture(width,bias,DYNAMIC | UNBOUNDED);
    assert(!lk_fdt_open(blob,size,&tree));
    assert(!lk_device_memory_discover(&tree,extra,2,&map) && map.total_usable==0x5000);
    const unsigned int cases[] = {TRANSLATED, DUPLICATE};
    for (unsigned int i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        size = fixture(width, bias, cases[i]);
        assert(lk_fdt_open(blob, size, &tree) == 0);
        assert(lk_device_memory_discover(&tree, extra, 2, &map) < 0);
        assert(map.usable_count == 0);
    }
}

static void interval_oracle(void)
{
    lk_u32 seed = 0x12345678;
    for (unsigned int iteration = 0; iteration < 32; ++iteration) {
        struct lk_memory_map map = {0};
        unsigned char free_pages[0x90];
        memset(free_pages, 1, sizeof(free_pages));
        assert(!lk_memory_add_range(map.banks, &map.bank_count, LK_MEMORY_MAX_BANKS,
                                     0x1000, 0x9000));
        for (unsigned int i = 0; i < 16; ++i) {
            seed = seed * 1664525U + 1013904223U;
            lk_u64 base = (seed % 0xc0) * 0x100ULL;
            lk_u64 size = ((seed >> 16) % 0x30) * 0x100ULL;
            assert(!lk_memory_add_range(map.reserved, &map.reserved_count,
                                         LK_MEMORY_MAX_RESERVED, base, size));
            for (unsigned int page = 0; page < sizeof(free_pages); ++page) {
                lk_u64 address = 0x1000 + page * 0x100;
                if (address >= base && address < base + size) free_pages[page] = 0;
            }
        }
        assert(!lk_memory_finalize(&map));
        lk_u64 expected_bytes = 0;
        for (unsigned int page = 0; page < sizeof(free_pages); ++page) {
            lk_u64 address = 0x1000 + page * 0x100;
            int present = 0;
            for (lk_u32 i = 0; i < map.usable_count; ++i) {
                if (address >= map.usable[i].base &&
                    address < map.usable[i].base + map.usable[i].size) ++present;
            }
            assert(present == free_pages[page]);
            if (present) expected_bytes += 0x100;
        }
        assert(map.total_usable == expected_bytes);
    }
    struct lk_memory_map map = {0};
    map.bank_count = LK_MEMORY_MAX_BANKS + 1;
    map.usable_count = 1;
    assert(lk_memory_finalize(&map) < 0 && !map.usable_count);
    lk_u32 count = 2;
    struct lk_memory_range one[1];
    assert(lk_memory_add_range(one, &count, 1, 0, 1) < 0);
}

#ifdef LK_DIAGNOSTIC_RAMOOPS
static void persistent_profile_tests(void)
{
    const char base[] = "ramoops.mem_address=0x48090000 ramoops.mem_size=0xe0000 "
                        "ramoops.console_size=0x40000 ramoops.pmsg_size=0x10000";
    const char suffixes[][80] = {"", " ramoops.ecc=0 ramoops.ftrace_size=4096",
        " ramoops.ecc=1", " ramoops.ftrace_size=0", " ramoops.record_size=8192",
        " ramoops.mem_type=2", " ramoops.mem_address=0x48090000",
        " ramoops.console_size=18446744073709551616", " ramoops.ecc=0x"};
    for (unsigned int variant = 0; variant < 17; ++variant) {
        used = strings_used = 0;
        memset(structure, 0, sizeof(structure)); memset(strings, 0, sizeof(strings));
        memset(blob, 0, sizeof(blob));
        begin(""); number("#address-cells", 2); number("#size-cells", 2);
        begin("chosen");
        char args[512];
        snprintf(args, sizeof(args), "%s%s", base, variant < 9 ? suffixes[variant] : "");
        if (variant == 13) args[0] = 0; /* no required parameters */
        prop("bootargs", args, (unsigned int)strlen(args) + 1); emit(2);
        begin("reserved-memory"); number("#address-cells", 2); number("#size-cells", 2);
        if (variant == 12) number("ranges", 1); else prop("ranges", NULL, 0);
        begin(variant == 14 ? "mblock-42-pstore" :
              variant == 15 ? "mblock--pstore" : "mblock-2-pstore");
        reg("reg", 2, variant == 9 ? 0x480a0000 : 0x48090000, 0xe0000);
        prop("compatible", "mediatek,pstore", 16);
        if (variant != 10) prop("no-map", NULL, 0);
        if (variant == 11) prop("status", "disabled", 9);
        emit(2);
        if (variant == 16) {
            begin("mblock-43-pstore");
            reg("reg", 2, 0x48090000, 0xe0000);
            prop("compatible", "mediatek,pstore", 16); prop("no-map", NULL, 0); emit(2);
        }
        emit(2); emit(2); emit(9);
        unsigned int structure_offset = 56, strings_offset = structure_offset + used;
        write32(blob, 0xd00dfeed); write32(blob + 4, strings_offset + strings_used);
        write32(blob + 8, structure_offset); write32(blob + 12, strings_offset);
        write32(blob + 16, 40); write32(blob + 20, 17); write32(blob + 24, 16);
        write32(blob + 32, strings_used); write32(blob + 36, used);
        memcpy(blob + structure_offset, structure, used);
        memcpy(blob + strings_offset, strings, strings_used);
        struct lk_fdt tree;
        struct lk_memory_range range = {0, 0};
        assert(!lk_fdt_open(blob, strings_offset + strings_used, &tree));
        int status = lk_device_persistent_console(&tree, &range);
        if (variant < 2 || variant == 14) {
            assert(!status && range.base == 0x4811f000 && range.size == 0x40000);
        } else assert(status < 0 && !range.base && !range.size);
    }
}
#endif

int main(int argc, char **argv)
{
    struct lk_memory_range outer={0x1000,0x1000}, inner={0x1000,0x1000};
    assert(lk_memory_range_contains(&outer,&inner));
    inner=(struct lk_memory_range){0x1800,0x800}; assert(lk_memory_range_contains(&outer,&inner));
    inner.size++; assert(!lk_memory_range_contains(&outer,&inner));
    inner=(struct lk_memory_range){0xfff,1}; assert(!lk_memory_range_contains(&outer,&inner));
    inner=(struct lk_memory_range){0x1000,0}; assert(!lk_memory_range_contains(&outer,&inner));
    outer=(struct lk_memory_range){~(lk_u64)0-3,8}; inner=outer;
    assert(!lk_memory_range_contains(&outer,&inner));
    assert(!lk_memory_range_contains(0,&inner));
    if (argc == 2) {
        FILE *file = fopen(argv[1], "rb"); assert(file);
        unsigned char *data = malloc(LK_FDT_MAX_SIZE + 1); assert(data);
        size_t size = fread(data, 1, LK_FDT_MAX_SIZE + 1, file);
        assert(!ferror(file) && size <= LK_FDT_MAX_SIZE); fclose(file);
        struct lk_fdt tree;
        struct lk_memory_map map;
        assert(lk_fdt_open(data, size, &tree) == 0);
        assert(lk_device_memory_discover(&tree, NULL, 0, &map) == 0);
#ifdef LK_DIAGNOSTIC_RAMOOPS
        struct lk_memory_range persistent;
        assert(!lk_device_persistent_console(&tree, &persistent));
        printf("corot persistent console: base=0x%llx size=0x%llx\n",
               (unsigned long long)persistent.base, (unsigned long long)persistent.size);
#endif
        printf("RAM=%llu usable=%llu banks=%u reservations=%u dynamic=%u\n",
               (unsigned long long)map.total_ram, (unsigned long long)map.total_usable,
               map.bank_count, map.reserved_count, map.dynamic_count);
        for (lk_u32 i = 0; i < map.usable_count; ++i) {
            printf("candidate [0x%llx, 0x%llx)\n", (unsigned long long)map.usable[i].base,
                   (unsigned long long)(map.usable[i].base + map.usable[i].size));
        }
        free(data);
        return 0;
    }
    exercise(1, 0); exercise(2, 0); exercise(2, 0x100000000ULL);
    interval_oracle();
#ifdef LK_DIAGNOSTIC_RAMOOPS
    persistent_profile_tests();
#endif
    struct lk_fdt tree;
    struct lk_memory_map map;
    unsigned int size = fixture(2, 0, OVERFLOW);
    assert(!lk_fdt_open(blob, size, &tree));
    assert(lk_device_memory_discover(&tree, NULL, 0, &map) < 0 && map.usable_count == 0);
    size = fixture(2, 0, WRONG_CELLS);
    assert(!lk_fdt_open(blob, size, &tree));
    assert(lk_device_memory_discover(&tree, NULL, 0, &map) == -3 && map.usable_count == 0);
    puts("Memory maps: cells, >4GiB, exclusions, dynamics, overflow and selection passed");
    return 0;
}
