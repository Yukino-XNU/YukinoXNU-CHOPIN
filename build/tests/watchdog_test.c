#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <platform/watchdog.h>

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


enum { WRONG_BASE=1, SHORT_REG=2, DISABLED_NODE=4, DUP_NODE=8,
       WRONG_COMPATIBLE=16, WRONG_ROOT_CELLS=32, NO_REG=64, BAD_STRINGS=128 };

static unsigned int fixture(unsigned int flags)
{
    used = strings_used = 0;
    memset(structure, 0, sizeof(structure)); memset(strings, 0, sizeof(strings));
    memset(blob, 0, sizeof(blob));
    begin(""); number("#address-cells", flags & WRONG_ROOT_CELLS ? 1 : 2);
    number("#size-cells", 2);
    for (unsigned int i=0; i<(flags & DUP_NODE ? 2U : 1U); ++i) {
        begin(i ? "watchdog@other" : "watchdog@1C007000");
        const char compatible[]="mediatek,mt6985-wdt\0mediatek,mt6589-wdt";
        if (flags & WRONG_COMPATIBLE) prop("compatible","mediatek,mt6589-wdt",sizeof("mediatek,mt6589-wdt"));
        else prop("compatible",compatible,sizeof(compatible)-(flags & BAD_STRINGS ? 1 : 0));
        if (!(flags & NO_REG)) reg("reg",2,flags & WRONG_BASE ? 0x10007000 : 0x1c007000,
                                           flags & SHORT_REG ? 4 : 0x100);
        if (flags & DISABLED_NODE) prop("status","disabled",9);
        emit(2);
    }
    emit(2); emit(9);
    unsigned int structure_offset=56, strings_offset=structure_offset+used;
    write32(blob,0xd00dfeed); write32(blob+4,strings_offset+strings_used);
    write32(blob+8,structure_offset); write32(blob+12,strings_offset);
    write32(blob+16,40); write32(blob+20,17); write32(blob+24,16);
    write32(blob+32,strings_used); write32(blob+36,used);
    memcpy(blob+structure_offset,structure,used); memcpy(blob+strings_offset,strings,strings_used);
    return strings_offset+strings_used;
}

int main(int argc, char **argv)
{
    struct lk_fdt tree;
    struct lk_memory_range resource={0};
    if (argc==2) {
        FILE *file=fopen(argv[1],"rb"); assert(file);
        unsigned char *data=malloc(LK_FDT_MAX_SIZE+1); assert(data);
        size_t size=fread(data,1,LK_FDT_MAX_SIZE+1,file);
        assert(!ferror(file) && size<=LK_FDT_MAX_SIZE && !fclose(file));
        assert(!lk_fdt_open(data,size,&tree));
        assert(!mt6985_watchdog_resource(&tree,&resource));
        printf("MT6985 AP watchdog: base=0x%llx size=0x%llx (offline, no MMIO)\n",
                (unsigned long long)resource.base,(unsigned long long)resource.size);
        free(data); return 0;
    }
    unsigned int size=fixture(0);
    assert(!lk_fdt_open(blob,size,&tree));
    assert(!mt6985_watchdog_resource(&tree,&resource));
    assert(resource.base==0x1c007000 && resource.size==0x100);
    for (unsigned int flag=WRONG_BASE;flag<=BAD_STRINGS;flag<<=1) {
        resource=(struct lk_memory_range){0,0};
        size=fixture(flag); assert(!lk_fdt_open(blob,size,&tree));
        assert(mt6985_watchdog_resource(&tree,&resource)<0);
        assert(!resource.base && !resource.size);
    }
    lk_u32 words[66], saved[66], before, after;
    for (unsigned int i=0;i<66;++i) words[i]=0xa5a50000U+i;
    words[1]=0x7d; memcpy(saved,words,sizeof(words));
    assert(!mt6985_watchdog_stop(words+1,0x100,&before,&after));
    assert(before==0x7d && after==0x2200007c);
    saved[1]=0x2200007c; assert(!memcmp(words,saved,sizeof(words)));
    words[1]=0x7c; memcpy(saved,words,sizeof(words));
    assert(!mt6985_watchdog_stop(words+1,0x100,&before,&after));
    assert(before==after && after==0x7c && !memcmp(words,saved,sizeof(words)));
    words[1]=0xffffffff; memcpy(saved,words,sizeof(words));
    assert(mt6985_watchdog_stop(words+1,0x100,&before,&after)<0);
    assert(!memcmp(words,saved,sizeof(words)));
    assert(mt6985_watchdog_stop((unsigned char *)words+1,0x100,&before,&after)<0);
    assert(mt6985_watchdog_stop(words,3,&before,&after)<0);
    assert(mt6985_watchdog_stop(NULL,0x100,&before,&after)<0);
    puts("MT6985 watchdog: FDT resource guards, EN-only stop, adjacent registers preserved");
    return 0;
}
