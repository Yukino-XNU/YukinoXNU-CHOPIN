#include <lk/endian.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <lk/fdt.h>

static unsigned char blob[256];

static void put32(unsigned int at, lk_u32 value)
{
    blob[at] = value >> 24;
    blob[at + 1] = value >> 16;
    blob[at + 2] = value >> 8;
    blob[at + 3] = value;
}

static void fixture(void)
{
    memset(blob, 0, sizeof(blob));
    put32(0, 0xd00dfeed); put32(4, 180);
    put32(8, 56); put32(12, 128); put32(16, 40);
    put32(20, 17); put32(24, 16); put32(32, 52); put32(36, 72);
    put32(56, 1); /* root, empty name */
    put32(64, 1); memcpy(blob + 68, "chosen", 7);
    put32(76, 3); put32(80, 8); put32(84, 0);
    put32(88, 1); put32(92, 0x1000);
    put32(96, 3); put32(100, 4); put32(104, 19); put32(108, 0x2000);
    put32(112, 2); put32(116, 2); put32(120, 4); put32(124, 9);
    memcpy(blob + 128, "linux,initrd-start", 19);
    memcpy(blob + 147, "linux,initrd-end", 17);
}

int main(int argc, char **argv)
{
    struct lk_fdt tree;
    lk_u64 value;
    if (argc == 2) {
        unsigned char *data = malloc(LK_FDT_MAX_SIZE);
        assert(data);
        FILE *file = fopen(argv[1], "rb");
        assert(file);
        size_t size = fread(data, 1, LK_FDT_MAX_SIZE, file);
        assert(!ferror(file) && feof(file));
        fclose(file);
        assert(lk_fdt_open(data, size, &tree) == 0);
        printf("Live FDT validated: %u bytes\n", tree.total_size);
        if (!lk_fdt_chosen_u64(&tree, "linux,initrd-start", &value)) {
            printf("initrd start: 0x%llx\n", (unsigned long long)value);
        }
        if (!lk_fdt_chosen_u64(&tree, "linux,initrd-end", &value)) {
            printf("initrd end: 0x%llx\n", (unsigned long long)value);
        }
        free(data);
        return 0;
    }
    unsigned char endian[16];
    for (unsigned int offset = 0; offset < 8; ++offset) {
        endian[offset] = 0x12; endian[offset + 1] = 0x34;
        endian[offset + 2] = 0x56; endian[offset + 3] = 0x78;
        assert(lk_read_be32(endian + offset) == 0x12345678);
        assert(lk_read_le32(endian + offset) == 0x78563412);
    }
    fixture();
    unsigned char unaligned[260];
    for (unsigned int offset = 0; offset < 4; ++offset) {
        memcpy(unaligned + offset, blob, sizeof(blob));
        assert(!lk_fdt_open(unaligned + offset, sizeof(blob), &tree));
        assert(!lk_fdt_chosen_u64(&tree, "linux,initrd-start", &value) && value == 0x100001000ULL);
    }
    assert(lk_fdt_open(blob, sizeof(blob), &tree) == 0);
    assert(lk_fdt_chosen_u64(&tree, "linux,initrd-start", &value) == 0);
    assert(value == 0x100001000ULL);
    assert(lk_fdt_chosen_u64(&tree, "linux,initrd-end", &value) == 0 && value == 0x2000);
    assert(lk_fdt_chosen_u64(&tree, "absent", &value) == -2);
    assert(tree.chosen_offset == 20 && tree.chosen_size == 36);
    fixture(); put32(104, 0); /* Duplicate chosen key must not return the first. */
    assert(!lk_fdt_open(blob, sizeof(blob), &tree));
    value = 0xdeadbeef;
    assert(lk_fdt_chosen_u64(&tree, "linux,initrd-start", &value) == -1 && value == 0xdeadbeef);
    fixture(); memcpy(blob + 68, "absent", 7);
    assert(!lk_fdt_open(blob, sizeof(blob), &tree) && !tree.chosen_offset);
    assert(lk_fdt_chosen_u64(&tree, "linux,initrd-start", &value) == -2 && value == 0xdeadbeef);
    fixture(); blob[179] = 0xa5; /* Unused trailing bytes may be nonzero. */
    assert(!lk_fdt_open(blob, sizeof(blob), &tree));
    assert(!lk_fdt_chosen_u64(&tree, "linux,initrd-end", &value) && value == 0x2000);
    fixture(); memset(blob + 147, 'x', 33); /* A referenced name must still terminate. */
    assert(lk_fdt_open(blob, sizeof(blob), &tree) == -1);
    fixture(); assert(!lk_fdt_open(blob, sizeof(blob), &tree));
    for (unsigned int size = 0; size < 180; ++size) {
        assert(lk_fdt_open(blob, size, &tree) == -1);
    }
    put32(80, 0xffffffff); /* property overrun */
    assert(lk_fdt_open(blob, sizeof(blob), &tree) == -1);
    fixture(); put32(84, 52); /* name outside strings */
    assert(lk_fdt_open(blob, sizeof(blob), &tree) == -1);
    fixture(); put32(16, 56); /* reserved map overlapping structure */
    assert(lk_fdt_open(blob, sizeof(blob), &tree) == -1);
    fixture(); put32(124, 0); /* missing FDT_END */
    assert(lk_fdt_open(blob, sizeof(blob), &tree) == -1);
    fixture(); put32(12, 0xfffffff0); /* string table overflow */
    assert(lk_fdt_open(blob, sizeof(blob), &tree) == -1);
    puts("FDT bounds, reserve map, 32/64-bit chosen and truncation tests passed");
    return 0;
}
