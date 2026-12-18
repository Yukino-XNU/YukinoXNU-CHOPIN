#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <platform/xnu.h>
#include <lk/adt.h>
#include <lk/endian.h>
#include <lk/fdt.h>
#ifdef LK_XNU_BOOTSTRAP
static void platform_handoff(const struct lk_fdt *tree)
{
    /* Serialization fixture only: these bytes are never used as entropy. */
    const unsigned char seed[64] = {1};
    struct lk_framebuffer fb = {.base = 0xfe612000, .size = 4880ULL * 2712,
        .width = 1220, .height = 2712, .stride = 4880, .format = LK_PIXEL_ARGB8888};
    struct lk_xnu_environment env = {.tree = tree, .framebuffer = &fb, .random_seed = seed};
    unsigned char data[4096]; struct lk_adt_writer w; lk_u32 size, length; const void *value;
    assert(!lk_adt_init(&w, data, sizeof(data)) && !lk_adt_begin(&w, "device-tree"));
    assert(!mt6985_xnu_describe(&w, &env) && !lk_adt_end(&w) && !lk_adt_finish(&w, &size));
    assert(!lk_adt_lookup(data, size, "/yukino-entropy", "method-fid", &value, &length));
    assert(length == 4 && lk_read_le32(value) == 0x8200026a);
    assert(!lk_adt_lookup(data, size, "/yukino-entropy", "argument", &value, &length));
    assert(length == 4 && lk_read_le32(value) == 0x74726e67);
    assert(!lk_adt_lookup(data, size, "/yukino-framebuffer", "reg", &value, &length));
    assert(length == 16 && lk_read_le64(value) == fb.base && lk_read_le64((const unsigned char *)value + 8) == fb.size);
    assert(!lk_adt_lookup(data, size, "/yukino-framebuffer", "display-reg", &value, &length));
    assert(length == 112 && lk_read_le64(value) == 0x14402000 &&
           lk_read_le64((const unsigned char *)value + 96) == 0x14602000);
    assert(!lk_adt_lookup(data, size, "/yukino-storage", "reg", &value, &length));
    assert(length == 16 && lk_read_le64(value) == 0x112b0000 &&
           lk_read_le64((const unsigned char *)value + 8) == 0x2300);
    assert(!lk_adt_lookup(data, size, "/yukino-storage", "read-only", &value, &length));
    assert(length == 4 && lk_read_le32(value) == 1);
    env.root_partition = "userdata";
    assert(!lk_adt_init(&w,data,sizeof(data)) && !lk_adt_begin(&w,"device-tree"));
    assert(!mt6985_xnu_describe(&w,&env) && !lk_adt_end(&w) && !lk_adt_finish(&w,&size));
    assert(!lk_adt_lookup(data,size,"/yukino-storage","root-partition",&value,&length));
    assert(length==9 && !memcmp(value,"userdata",9));
    assert(!lk_adt_lookup(data,size,"/yukino-storage","read-only",&value,&length));
    assert(length==4 && lk_read_le32(value)==0);
    assert(!lk_adt_lookup(data,size,"/yukino-touch","reg",&value,&length));
    assert(length==16 && lk_read_le64(value)==0x11016000 && lk_read_le64((const unsigned char *)value+8)==0x100);
    assert(!lk_adt_lookup(data,size,"/yukino-touch","pins",&value,&length));
    assert(length==24 && lk_read_le32(value)==3 && lk_read_le32((const unsigned char *)value+4)==8);
    assert(!lk_adt_lookup(data,size,"/yukino-touch","raw-bounds",&value,&length));
    assert(!lk_adt_lookup(data,size,"/yukino-power","i2c-resources",&value,&length));
    assert(length==72 && lk_read_le32(value)==0x11f05000 &&
           lk_read_le32((const unsigned char *)value+24)==0x11280000 &&
           lk_read_le32((const unsigned char *)value+48)==0x11f02000);
    assert(!lk_adt_lookup(data,size,"/yukino-power","bc12-phy",&value,&length));
    assert(length==16 && lk_read_le64(value)==0x11e40000 &&
           lk_read_le64((const unsigned char *)value+8)==0x400);
    assert(!lk_adt_lookup(data,size,"/yukino-touch","raw-bounds",&value,&length));
    assert(length==8 && lk_read_le32(value)==12200 && lk_read_le32((const unsigned char *)value+4)==27120);
    env.random_seed = NULL; assert(mt6985_xnu_describe(&w, &env));
    env.random_seed = seed; env.framebuffer = NULL; assert(mt6985_xnu_describe(&w, &env));
    assert(!lk_adt_lookup(data,size,"/yukino-buttons","compatible",&value,&length));
    assert(length==sizeof("xiaomi,corot-keys") && !memcmp(value,"xiaomi,corot-keys",length));
    assert(!lk_adt_lookup(data,size,"/yukino-buttons","pmif-reg",&value,&length) && length==16);
    assert(lk_read_le64(value)==0x1c804000);
    assert(!lk_adt_lookup(data,size,"/wlan","registers",&value,&length));
    assert(length==128 && lk_read_le64(value)==0x1c001000 &&
           lk_read_le64((const unsigned char *)value+96)==0x112f0000);
    assert(!lk_adt_lookup(data,size,"/wlan","pins",&value,&length));
    assert(length==12 && lk_read_le32(value)==239 && lk_read_le32((const unsigned char *)value+4)==241);
    puts("Captured FDT -> XNU firmware entropy/display/storage/input ADT passed; no MMIO");
}
#endif

static unsigned char blob[1024];
static unsigned at;
static const char names[] = "#address-cells\0#size-cells\0compatible\0reg\0status\0ranges\0";
enum { SIZE = sizeof("#address-cells"), COMPAT = SIZE + sizeof("#size-cells"),
       REG = COMPAT + sizeof("compatible"), STATUS = REG + sizeof("reg"), RANGES = STATUS + sizeof("status") };
static void be(unsigned offset, lk_u32 value)
{
    for (unsigned i = 0; i < 4; ++i) blob[offset + i] = value >> (24 - i * 8);
}
static void token(lk_u32 value) { be(at, value); at += 4; }
static void begin(const char *name)
{
    token(1); size_t size = strlen(name) + 1;
    memcpy(blob + at, name, size); at = (at + size + 3) & ~3U;
}
static void property(unsigned name, const void *data, unsigned size)
{
    token(3); token(size); token(name); memcpy(blob + at, data, size); at = (at + size + 3) & ~3U;
}
static unsigned fixture(unsigned mode)
{
    memset(blob, 0, sizeof(blob)); at = 56; begin("");
    const unsigned char cells[] = {0, 0, 0, 2};
    property(0, cells, 4); property(SIZE, cells, 4);
    for (unsigned n = 0; n < (mode == 4 ? 2U : 1U); ++n) {
        begin(n ? "other-gic" : "interrupt-controller");
        property(COMPAT, "arm,gic-v3", sizeof("arm,gic-v3"));
        unsigned char values[32];
        const lk_u32 words[] = {0, 0x0c400000, 0, mode == 1 ? 0x1000U : 0x40000U,
                              0, mode == 2 ? 0x0c450000U : 0x0c440000U, 0, 0x200000};
        for (unsigned i = 0; i < 8; ++i)
            for (unsigned j = 0; j < 4; ++j) values[i * 4 + j] = words[i] >> (24 - j * 8);
        property(REG, values, mode == 5 ? 16 : 32);
        if (mode == 3) property(STATUS, "disabled", sizeof("disabled"));
        token(2);
    }
    token(2); token(9);
    unsigned strings = at; memcpy(blob + at, names, sizeof(names)); at += sizeof(names);
    be(0, 0xd00dfeed); be(4, at); be(8, 56); be(12, strings); be(16, 40);
    be(20, 17); be(24, 16); be(32, sizeof(names)); be(36, strings - 56);
    return at;
}
static void identity_bus_test(void)
{
    for (unsigned mode=0;mode<8;++mode) {
        memset(blob,0,sizeof(blob));at=56;begin("");
        const unsigned char two[4]={0,0,0,2},three[4]={0,0,0,3};
        property(0,two,4);property(SIZE,two,4);
        for (unsigned n=0;n<(mode==6 ? 2U:1U);++n) {
            begin(mode==7 ? "other":"soc");
            property(0,mode==4 ? three:two,4);property(SIZE,two,4);
            property(COMPAT,mode==5 ? "not-a-bus!":"simple-bus",11);
            if (mode!=1) property(RANGES,two,mode==2 ? 4:0);
            if (mode==3) property(STATUS,"disabled",9);
            begin("storage@112b0000");property(COMPAT,"test,storage",13);
            unsigned char reg[16]={0,0,0,0,0x11,0x2b,0,0,0,0,0,0,0,0,0x23,0};
            property(REG,reg,sizeof(reg));token(2);token(2);
        }
        token(2);token(9);unsigned strings=at;memcpy(blob+at,names,sizeof(names));at+=sizeof(names);
        be(0,0xd00dfeed);be(4,at);be(8,56);be(12,strings);be(16,40);
        be(20,17);be(24,16);be(32,sizeof(names));be(36,strings-56);
        struct lk_fdt tree;assert(!lk_fdt_open(blob,at,&tree));
        struct lk_memory_range reg={0xaaaa,0xbbbb};
        struct lk_fdt_resource_request q={.compatible="test,storage",.first_address=0x112b0000,
            .ranges=&reg,.capacity=1};
        int error=lk_fdt_identity_bus_resources(&tree,"soc",&q);
        if (!mode) assert(!error && q.count==1 && reg.base==0x112b0000 && reg.size==0x2300);
        else assert(error && !q.count && reg.base==0xaaaa && reg.size==0xbbbb);
    }
}

static void apple_tree(struct lk_xnu_io io)
{
    unsigned char data[2048]; struct lk_adt_writer w; lk_u32 size, length; const void *value;
    assert(!lk_adt_init(&w, data, sizeof(data)) && !lk_adt_begin(&w, "device-tree"));
    assert(!lk_xnu_write_io(&w, &io) && !lk_adt_end(&w) && !lk_adt_finish(&w, &size));
    assert(!lk_adt_lookup(data, size, "/arm-io", "ranges", &value, &length) && length == 24);
    assert(lk_read_le64(value) == 0 && lk_read_le64((const unsigned char *)value + 8) == io.soc.base);
    assert(!lk_adt_lookup(data, size, "/arm-io/gic", "reg", &value, &length) && length == 32);
    assert(lk_read_le64(value) == io.gicd.base - io.soc.base);
    assert(lk_read_le64((const unsigned char *)value + 16) == io.gicr.base - io.soc.base);
    assert(lk_adt_lookup(data, size, "/arm-io/uart0", "reg", &value, &length) == -2);
    for (unsigned mode = 0; mode < 5; ++mode) {
        struct lk_xnu_io invalid = io;
        if (mode == 0) invalid.gicr = invalid.gicd;
        if (mode == 1) invalid.gicd.size = 1;
        if (mode == 2) invalid.soc.base = ~(lk_u64)0 - 1;
        if (mode == 3) invalid.pl011 = invalid.gicd;
        if (mode == 4) invalid.gicr.base = io.soc.base + io.soc.size;
        assert(!lk_adt_init(&w, data, sizeof(data)) && !lk_adt_begin(&w, "device-tree"));
        unsigned used = w.used; assert(lk_xnu_write_io(&w, &invalid)); assert(w.used == used);
    }
}
int main(int argc, char **argv)
{
    struct lk_fdt tree; struct lk_xnu_io io;
    if (argc == 2) {
        FILE *file = fopen(argv[1], "rb"); assert(file);
        unsigned char *data = malloc(LK_FDT_MAX_SIZE + 1); assert(data);
        size_t size = fread(data, 1, LK_FDT_MAX_SIZE + 1, file);
        assert(!ferror(file) && size <= LK_FDT_MAX_SIZE && !fclose(file));
        assert(!lk_fdt_open(data, size, &tree) && !mt6985_xnu_resources(&tree, &io));
        apple_tree(io);
#ifdef LK_XNU_BOOTSTRAP
        platform_handoff(&tree);
#endif
        free(data);
        puts("Captured MT6985 FDT resources and Apple bus translation verified (no MMIO)"); return 0;
    }
    assert(argc == 1);
    identity_bus_test();
    for (unsigned mode = 0; mode < 6; ++mode) {
        unsigned size = fixture(mode); assert(!lk_fdt_open(blob, size, &tree));
        memset(&io, 0xa5, sizeof(io)); int status = mt6985_xnu_resources(&tree, &io);
        if (!mode) {
            assert(!status && io.gicd.base == 0x0c400000 && io.gicr.base == 0x0c440000);
            apple_tree(io);
        } else {
            assert(status);
            const unsigned char *bytes = (const void *)&io;
            for (unsigned i = 0; i < sizeof(io); ++i) assert(!bytes[i]);
        }
    }
    puts("MT6985 XNU resources: bounded FDT, duplicates, wrong maps, disabled nodes and LE ADT passed");
}
