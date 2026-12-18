#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <platform/bootinfo.h>

static unsigned char blob[512], tag[32];
static const char names[] = "atag,videolfb\0atag,videolfb-fb_base_l\0"
                            "atag,videolfb-fb_base_h\0atag,videolfb-vramSize\0";
enum { LOW = sizeof("atag,videolfb"), HIGH = LOW + sizeof("atag,videolfb-fb_base_l"),
       SIZE = HIGH + sizeof("atag,videolfb-fb_base_h") };

static void be32(unsigned char *p, lk_u32 value)
{
    p[0] = value >> 24; p[1] = value >> 16; p[2] = value >> 8; p[3] = value;
}

static void le32(unsigned char *p, lk_u32 value)
{
    p[3] = value >> 24; p[2] = value >> 16; p[1] = value >> 8; p[0] = value;
}

static void prop(unsigned int *at, unsigned int name, const void *value, unsigned int size)
{
    be32(blob + *at, 3); be32(blob + *at + 4, size); be32(blob + *at + 8, name);
    memcpy(blob + *at + 12, value, size);
    *at = (*at + 12 + size + 3) & ~3U;
}

static unsigned int fixture(unsigned int length, lk_u32 low)
{
    memset(blob, 0, sizeof(blob));
    be32(blob + 56, 1); /* empty root name */
    be32(blob + 64, 1); memcpy(blob + 68, "chosen", 7);
    unsigned int at = 76;
    prop(&at, 0, tag, length);
    unsigned char value[4];
    be32(value, low); prop(&at, LOW, value, 4);
    be32(value, 1); prop(&at, HIGH, value, 4);
    be32(value, 0x20000); prop(&at, SIZE, value, 4);
    be32(blob + at, 2); be32(blob + at + 4, 2); be32(blob + at + 8, 9); at += 12;
    memcpy(blob + at, names, sizeof(names));
    be32(blob, 0xd00dfeed); be32(blob + 4, at + sizeof(names));
    be32(blob + 8, 56); be32(blob + 12, at); be32(blob + 16, 40);
    be32(blob + 20, 17); be32(blob + 24, 16);
    be32(blob + 32, sizeof(names)); be32(blob + 36, at - 56);
    return at + sizeof(names);
}

int main(int argc, char **argv)
{
    struct lk_fdt tree;
    struct mt6985_boot_framebuffer info;
    if (argc == 2) {
        FILE *file = fopen(argv[1], "rb"); assert(file);
        unsigned char *data = malloc(LK_FDT_MAX_SIZE + 1); assert(data);
        size_t size = fread(data, 1, LK_FDT_MAX_SIZE + 1, file);
        assert(!ferror(file) && size <= LK_FDT_MAX_SIZE); fclose(file);
        assert(!lk_fdt_open(data, size, &tree));
        assert(!mt6985_boot_framebuffer(&tree, &info));
        printf("MT6985 framebuffer: base=0x%llx size=0x%llx flags=0x%x fps_x100=%u panel=%s\n",
               (unsigned long long)info.base, (unsigned long long)info.size,
               info.panel_flags, info.fps_x100, info.panel_name);
        free(data);
        return 0;
    }
    memset(tag, 0xa5, sizeof(tag));
    le32(tag, 0x1000); le32(tag + 4, 1); le32(tag + 8, 0x10001);
    le32(tag + 12, 6000); le32(tag + 16, 0x20000); memcpy(tag + 20, "panel", 6);
    unsigned int size = fixture(sizeof(tag), 0x1000);
    assert(!lk_fdt_open(blob, size, &tree));
    assert(!mt6985_boot_framebuffer(&tree, &info));
    assert(info.base == 0x100001000ULL && info.size == 0x20000 && info.fps_x100 == 6000);
    assert(info.panel_flags == 0x10001 && info.panel_name_size == 5);
    assert(!strcmp(info.panel_name, "panel"));
    size = fixture(sizeof(tag), 0x2000); /* independent BE cell disagrees */
    assert(!lk_fdt_open(blob, size, &tree));
    assert(mt6985_boot_framebuffer(&tree, &info) < 0);
    for (unsigned int length = 0; length < 26; ++length) {
        size = fixture(length, 0x1000);
        assert(!lk_fdt_open(blob, size, &tree));
        assert(mt6985_boot_framebuffer(&tree, &info) < 0);
    }
    memset(tag + 20, 'x', sizeof(tag) - 20); /* unterminated panel name */
    size = fixture(sizeof(tag), 0x1000);
    assert(!lk_fdt_open(blob, size, &tree));
    assert(mt6985_boot_framebuffer(&tree, &info) < 0);
    puts("MT6985 tag: native LE fields, BE cross-check, padding and truncation passed");
    return 0;
}
