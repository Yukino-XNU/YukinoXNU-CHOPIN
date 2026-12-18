#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <lk/adt.h>
#include <lk/xnu_abi.h>
#include <lk/xnu_payload.h>
#include <lk/xnu.h>
#include <lk/endian.h>

static void put32(unsigned char *p, lk_u32 v)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (unsigned char)(v >> (i * 8));
}
static void put64(unsigned char *p, lk_u64 v)
{
    for (unsigned i = 0; i < 8; ++i) p[i] = (unsigned char)(v >> (i * 8));
}
static void trees(void)
{
    unsigned char buffer[2049], copy[2048];
    struct lk_adt_writer w;
    assert(!lk_adt_init(&w, buffer + 1, sizeof(buffer) - 1));
    assert(!lk_adt_begin(&w, "device-tree"));
    assert(!lk_adt_string(&w, "model", "Fixture"));
    assert(!lk_adt_begin(&w, "unused")); assert(!lk_adt_begin(&w, "nested"));
    assert(!lk_adt_string(&w, "foo", "bar")); assert(!lk_adt_end(&w)); assert(!lk_adt_end(&w));
    assert(!lk_adt_begin(&w, "chosen")); assert(!lk_adt_begin(&w, "memory-map"));
    assert(!lk_adt_u64_pair(&w, "RAMDisk", 0x123400000000ULL, 0x98765432));
    assert(!lk_adt_end(&w)); assert(!lk_adt_end(&w)); assert(!lk_adt_end(&w));
    lk_u32 size;
    assert(!lk_adt_finish(&w, &size));
    const void *value; lk_u32 length;
    assert(!lk_adt_lookup(buffer + 1, size, "/", "model", &value, &length));
    assert(length == 8 && !strcmp(value, "Fixture"));
    assert(!lk_adt_lookup(buffer + 1, size, "/chosen/memory-map", "RAMDisk", &value, &length));
    assert(length == 16 && lk_read_le64(value) == 0x123400000000ULL);
    assert(lk_read_le64((const unsigned char *)value + 8) == 0x98765432);
    assert(lk_adt_lookup(buffer + 1, size, "/chosen/missing", "RAMDisk", &value, &length) == -2);
    assert(!value && !length);
    assert(lk_adt_lookup(buffer + 1, size, "//chosen", "name", &value, &length) == -1);
    assert(lk_adt_lookup(buffer + 1, size, "/chosen/", "name", &value, &length) == -1);
    for (lk_u32 i = 0; i < size; ++i) assert(lk_adt_validate(buffer + 1, i));
    memcpy(copy, buffer + 1, size);
    put32(copy, 0xffffffff); assert(lk_adt_validate(copy, size));
    memcpy(copy, buffer + 1, size); put32(copy + 40, 0xffffffff); assert(lk_adt_validate(copy, size));
    unsigned seed = 8796;
    for (unsigned i = 0; i < 10000; ++i) {
        memcpy(copy, buffer + 1, size); seed = seed * 1664525U + 1013904223U;
        copy[seed % size] ^= (unsigned char)(seed >> 24);
        (void)lk_adt_validate(copy, size);
        (void)lk_adt_lookup(copy, size, "/chosen/memory-map", "RAMDisk", &value, &length);
    }
    assert(!lk_adt_init(&w, copy, sizeof(copy))); assert(!lk_adt_begin(&w, "root"));
    assert(lk_adt_string(&w, "name", "duplicate")); assert(lk_adt_finish(&w, &size) && !size);
    assert(!lk_adt_init(&w, copy, 12)); assert(lk_adt_begin(&w, "root"));
    assert(lk_adt_finish(&w, &size) && !size);
    assert(!lk_adt_init(&w, copy, sizeof(copy)));
    for (unsigned i = 0; i < LK_ADT_MAX_DEPTH; ++i) assert(!lk_adt_begin(&w, "a"));
    assert(lk_adt_begin(&w, "too-deep")); assert(lk_adt_finish(&w, &size));
}

static void arguments(void)
{
    struct lk_xnu_args_input in = {.virtual_base = 0xfffffff000000000ULL,
        .physical_base = 0x42000000, .memory_size = 0x4000000, .actual_memory_size = 0x400000000ULL,
        .top_of_kernel_data = 0x42200000, .adt_base = 0x42101000, .adt_size = 0x100,
        .command_line = "-v keepsyms=1"};
    struct lk_xnu_boot_args args;
    assert(!lk_xnu_build_args(&in, &args));
    assert(!lk_xnu_check_args(&args));
    assert(args.device_tree == in.virtual_base + 0x101000);
    assert(args.actual_memory_size == 16ULL * 1024 * 1024 * 1024);
    assert(args.revision == 2 && args.version == 2);
    unsigned char *wire = (void *)&args;
    assert(lk_read_le64(wire + 96) == args.device_tree);
    assert(!strcmp((const char *)wire + 108, "-v keepsyms=1"));
    struct lk_framebuffer fb = {.base = 0x180000000, .size = 4096, .width = 32, .height = 32,
        .stride = 128, .format = LK_PIXEL_ARGB8888};
    in.framebuffer = &fb; assert(!lk_xnu_build_args(&in, &args));
    assert(args.video.base == fb.base && args.video.depth == 32);
    fb.format = LK_PIXEL_RGB565; assert(!lk_xnu_build_args(&in, &args)); assert(!args.video.base);
    in.framebuffer = 0;
    char line[609]; memset(line, 'a', sizeof(line)); line[607] = 0;
    in.command_line = line; assert(!lk_xnu_build_args(&in, &args));
    line[607] = 'a'; line[608] = 0; assert(lk_xnu_build_args(&in, &args)); assert(!args.version);
    in.command_line = "bad\ncommand"; assert(lk_xnu_build_args(&in, &args));
    in.command_line = ""; in.adt_base = in.physical_base - 4;
    assert(lk_xnu_build_args(&in, &args));
    in.adt_base = 0x42101000; in.actual_memory_size = 1;
    assert(lk_xnu_build_args(&in, &args));
}

static void payloads(void)
{
    unsigned char bytes[256] = {0};
    memcpy(bytes, "YUKXNU01", 8); put32(bytes + 8, 1); put32(bytes + 12, 96);
    put64(bytes + 16, sizeof(bytes)); put64(bytes + 24, 96); put64(bytes + 32, 64);
    put64(bytes + 40, 160); put64(bytes + 48, 16); put64(bytes + 56, 176); put64(bytes + 64, 3);
    memcpy(bytes + 176, "-v", 3);
    struct lk_xnu_payload p;
    assert(!lk_xnu_payload_open(bytes, sizeof(bytes), &p));
    assert(p.kernel == bytes + 96 && p.ramdisk == bytes + 160 && !strcmp(p.command_line, "-v"));
    for (unsigned i = 0; i < sizeof(bytes); ++i) assert(lk_xnu_payload_open(bytes, i, &p));
    put64(bytes + 40, 112); assert(lk_xnu_payload_open(bytes, sizeof(bytes), &p));
    put64(bytes + 40, 160); put64(bytes + 32, ~(lk_u64)0); assert(lk_xnu_payload_open(bytes, sizeof(bytes), &p));
    put64(bytes + 32, 64); bytes[178] = 1; assert(lk_xnu_payload_open(bytes, sizeof(bytes), &p));
    bytes[178] = 0; put64(bytes + 72, 1); assert(lk_xnu_payload_open(bytes, sizeof(bytes), &p));
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--payload")) {
        FILE *file = fopen(argv[2], "rb"); assert(file);
        assert(!fseek(file, 0, SEEK_END)); long extent = ftell(file);
        assert(extent > 0 && (lk_u64)extent <= LK_XNU_MAX_IMAGE + LK_XNU_MAX_RAMDISK + 4096 && !fseek(file, 0, SEEK_SET));
        unsigned char *data = malloc((size_t)extent); assert(data);
        assert(fread(data, 1, (size_t)extent, file) == (size_t)extent); assert(!fclose(file));
        struct lk_xnu_payload payload; struct lk_xnu_image image;
        assert(!lk_xnu_payload_open(data, (lk_u64)extent, &payload));
        assert(!lk_xnu_inspect(payload.kernel, payload.kernel_size, &image));
        assert(image.count && image.entry);
        free(data); puts("Host payload and C runtime Mach-O decoder agree"); return 0;
    }
    assert(argc == 1);
    trees(); arguments(); payloads();
    puts("XNU ABI: Apple tree bounds/lookup, boot_args offsets, memory window, video and payload checks passed");
}
