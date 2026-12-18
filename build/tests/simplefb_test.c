#include <assert.h>
#include "fill_cases.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <lk/simplefb.h>
#include <lk/font.h>
#include <lk/device.h>
#include <lk/log.h>
#include <platform/bootinfo.h>

static unsigned char blob[8192], strings[2048];
static lk_u32 at, names_size;
enum { DISABLED=1, NO_STRIDE=2, DUPLICATE=4, PHANDLE=8, TRANSLATED=16,
       MULTIPLE=32, BAD_FORMAT=64, OUTSIDE=128, BAD_REG=256 };

static void be32(unsigned char *p, lk_u32 value)
{
    p[0]=value>>24; p[1]=value>>16; p[2]=value>>8; p[3]=value;
}

static void word(lk_u32 value) { be32(blob + at, value); at += 4; }
static void begin(const char *name)
{
    word(1); size_t size=strlen(name)+1;
    memcpy(blob+at,name,size); at=(at+size+3)&~3U;
}
static void prop(const char *name, const void *value, lk_u32 size)
{
    lk_u32 offset=names_size;
    size_t length=strlen(name)+1;
    assert(names_size+length < sizeof(strings));
    memcpy(strings+names_size,name,length); names_size+=length;
    word(3); word(size); word(offset);
    assert(at+size < sizeof(blob));
    memcpy(blob+at,value,size); at=(at+size+3)&~3U;
}
static void number(const char *name, lk_u32 value)
{
    unsigned char data[4]; be32(data,value); prop(name,data,4);
}
static void reg(const char *name, lk_u64 base, lk_u64 size, lk_u32 width)
{
    unsigned char data[16];
    for (lk_u32 i=0;i<width;++i) {
        be32(data+i*4,base>>(32*(width-1-i)));
        be32(data+(width+i)*4,size>>(32*(width-1-i)));
    }
    prop(name,data,width*8);
}
static lk_u32 fixture(lk_u32 width, lk_u64 base, lk_u32 flags)
{
    memset(blob,0,sizeof(blob)); names_size=0; at=56;
    begin(""); number("#address-cells",2); number("#size-cells",2);
    begin("memory@40000000"); prop("device_type","memory",7);
    reg("reg",0x40000000,0x8000000,2); word(2);
    begin("chosen"); number("#address-cells",width); number("#size-cells",width);
    if (flags&TRANSLATED) number("ranges",1);
    unsigned char tag[32]={0};
    lk_u64 tag_base=flags&OUTSIDE ? base-0x50000 : base;
    for (lk_u32 i=0;i<8;++i) tag[i]=tag_base>>(i*8);
    tag[8]=1; tag[18]=4; /* native LE VRAM size 0x40000 */
    memcpy(tag+20,"test-panel",11);
    prop("atag,videolfb",tag,sizeof(tag));
    number("atag,videolfb-fb_base_l",tag_base);
    number("atag,videolfb-fb_base_h",tag_base>>32);
    number("atag,videolfb-vramSize",0x40000);
    for (lk_u32 i=0;i<((flags&MULTIPLE)?2U:1U);++i) {
        char name[40];
        snprintf(name,sizeof(name),"framebuffer@%llx",(unsigned long long)(base+i*0x30000));
        begin(name);
        prop("compatible","simple-framebuffer",sizeof("simple-framebuffer"));
        if (flags&DISABLED) prop("status","disabled",9);
        reg("reg",base+i*0x30000,1296*128,width);
        if (flags&BAD_REG) number("reg",0);
        number("width",320); number("height",128);
        if (flags&DUPLICATE) number("width",320);
        if (!(flags&NO_STRIDE)) number("stride",1296);
        prop("format",flags&BAD_FORMAT ? "unknown!" : "a8r8g8b8",9);
        if (flags&PHANDLE) number("memory-region",1);
        word(2);
    }
    word(2); word(2); word(9);
    lk_u32 structure_end=at;
    memcpy(blob+at,strings,names_size); at+=names_size;
    be32(blob,0xd00dfeed); be32(blob+4,at);
    be32(blob+8,56); be32(blob+12,structure_end); be32(blob+16,40);
    be32(blob+20,17); be32(blob+24,16);
    be32(blob+32,names_size); be32(blob+36,structure_end-56);
    return at;
}

static void metadata(void)
{
    struct lk_fdt tree;
    struct lk_framebuffer fb;
    for (lk_u32 width=1;width<=2;++width) {
        lk_u64 base=width==1 ? 0x47000000 : 0x147000000ULL;
        lk_u32 size=fixture(width,base,0);
        assert(!lk_fdt_open(blob,size,&tree));
        assert(!lk_simplefb_from_fdt(&tree,&fb));
        assert(fb.base==base && fb.size==1296*128 && fb.width==320 && fb.stride==1296);
        assert(!lk_device_framebuffer(&tree,&fb));
    }
    const lk_u32 flags[]={DISABLED,NO_STRIDE,DUPLICATE,PHANDLE,TRANSLATED,MULTIPLE,BAD_FORMAT,BAD_REG};
    for (lk_u32 i=0;i<sizeof(flags)/sizeof(flags[0]);++i) {
        lk_u32 size=fixture(2,0x47000000,flags[i]);
        assert(!lk_fdt_open(blob,size,&tree));
        assert(lk_simplefb_from_fdt(&tree,&fb)<0);
    }
    lk_u32 size=fixture(2,0x47050000,OUTSIDE);
    assert(!lk_fdt_open(blob,size,&tree));
    assert(!lk_simplefb_from_fdt(&tree,&fb));
    assert(lk_device_framebuffer(&tree,&fb)<0);
}

static void renderer(void)
{
    for (unsigned int alignment=0;alignment<3;++alignment)
    for (unsigned int format=LK_PIXEL_XRGB8888;format<=LK_PIXEL_BGRA8888;++format) {
        lk_u32 bytes=format==LK_PIXEL_RGB565 ? 2 : 4;
        struct lk_framebuffer fb={.base=0x1000,.width=32,.height=2*LK_FONT_HEIGHT,
            .stride=32*bytes+(alignment ? 3 : 0),.size=(32*bytes+(alignment ? 3 : 0))*2*LK_FONT_HEIGHT,.format=format};
        unsigned char backing[8192];
        unsigned char *memory=backing+(alignment==2);
        const lk_u32 memory_size=sizeof(backing)-(alignment==2); memset(backing,0xa5,sizeof(backing));
        struct lk_fb_console console;
        assert(!lk_simplefb_bind(&console,&fb,memory+16,fb.size,1));
        for (lk_u32 i=0;i<memory_size;++i) assert(memory[i]==0xa5); /* bind writes nothing */
        lk_simplefb_clear(&console);
        const unsigned char bgr[]={0x20,0x18,0x10,0xff}, rgb[]={0x10,0x18,0x20,0xff}, rgb565[]={0xc4,0x10};
        const unsigned char rgba[]={0xff,0x20,0x18,0x10}, bgra[]={0xff,0x10,0x18,0x20};
        const unsigned char *background=bytes==2 ? rgb565 : format==LK_PIXEL_RGBA8888 ? rgba :
            format==LK_PIXEL_BGRA8888 ? bgra : format>=LK_PIXEL_XBGR8888 ? rgb : bgr;
        assert(!memcmp(memory+16,background,bytes));
        lk_simplefb_puts("!",&console);
        for (lk_u32 i=0;i<bytes;++i) assert(memory[16+5*fb.stride+7*bytes+i]==0xff);
        /* Native gray edge at ! x=8,y=5 has coverage 108, unlike a scaled bitmap. */
        const unsigned char edge[][4]={{0x7e,0x7a,0x75,0xff},{0x75,0x7a,0x7e,0xff},
            {0xcf,0x73,0,0},{0xff,0x7e,0x7a,0x75},{0xff,0x75,0x7a,0x7e}};
        const unsigned char *aa=bytes==2 ? edge[2] : format==LK_PIXEL_RGBA8888 ? edge[3] :
            format==LK_PIXEL_BGRA8888 ? edge[4] : format>=LK_PIXEL_XBGR8888 ? edge[1] : edge[0];
        assert(!memcmp(memory+16+5*fb.stride+8*bytes,aa,bytes));
        assert(!memcmp(memory+16,background,bytes));
        lk_simplefb_clear(&console);
        lk_simplefb_puts("A\nB",&console);
        unsigned char expected[LK_FONT_HEIGHT*128];
        for (lk_u32 y=0;y<LK_FONT_HEIGHT;++y) memcpy(expected+y*32*bytes,memory+16+(LK_FONT_HEIGHT+y)*fb.stride,32*bytes);
        lk_simplefb_puts("\nC",&console); /* row B scrolls to the first line */
        for (lk_u32 y=0;y<LK_FONT_HEIGHT;++y) assert(!memcmp(expected+y*32*bytes,memory+16+y*fb.stride,32*bytes));
        lk_simplefb_puts("\rZ\t0123456789\n",&console);
        assert(console.row<console.rows && console.column<=console.columns);
        for (lk_u32 y=0;y<fb.height;++y) {
            for (lk_u32 x=fb.width*bytes;x<fb.stride;++x) assert(memory[16+y*fb.stride+x]==0xa5);
        }
        for (lk_u32 i=0;i<16;++i) assert(memory[i]==0xa5);
        for (lk_u32 i=16+fb.size;i<memory_size;++i) assert(memory[i]==0xa5);
        assert(lk_simplefb_bind(&console,&fb,memory+16,fb.size-1,1)<0 && !console.pixels);
        lk_simplefb_puts("detached",&console);
        assert(lk_simplefb_bind(&console,&fb,memory+16,fb.size,0)<0);
        assert(lk_simplefb_bind(&console,&fb,memory+16,fb.size,4)<0);
        fb.base=~(lk_u64)0; assert(lk_simplefb_validate(&fb)<0);
        fb.base=0x1000; fb.stride=1; assert(lk_simplefb_validate(&fb)<0);
    }
    struct lk_framebuffer fb={.base=0x1000,.width=2*LK_FONT_WIDTH,.height=2*LK_FONT_HEIGHT,
        .stride=2*LK_FONT_WIDTH*4,.size=2*LK_FONT_WIDTH*4*2*LK_FONT_HEIGHT,.format=LK_PIXEL_ARGB8888};
    unsigned char scaled[2*LK_FONT_WIDTH*4*2*LK_FONT_HEIGHT];
    struct lk_fb_console console;
    assert(!lk_simplefb_bind(&console,&fb,scaled,sizeof(scaled),2));
    lk_simplefb_clear(&console); lk_simplefb_puts("!",&console);
    assert(!memcmp(scaled+10*fb.stride+14*4,"\xff\xff\xff\xff",4));
    assert(!memcmp(scaled+11*fb.stride+15*4,"\xff\xff\xff\xff",4));
}

static void glyph_cache_equivalence(void)
{
    static struct lk_fb_glyph_cache cache;
    static unsigned char reference[26000], cached[26000];
    char ascii[97];
    for (unsigned int i = 0; i < 95; ++i) ascii[i] = (char)(32 + i);
    ascii[95] = '\n'; ascii[96] = 0;
    for (unsigned int format = LK_PIXEL_XRGB8888; format <= LK_PIXEL_BGRA8888; ++format)
    for (unsigned int offset = 0; offset < 8; ++offset)
    for (unsigned int padding = 0; padding < 4; ++padding) {
        lk_u32 bytes = format == LK_PIXEL_RGB565 ? 2 : 4;
        struct lk_framebuffer fb = {.base = 0x1000, .width = 61, .height = 90,
            .stride = 61 * bytes + padding, .size = (61 * bytes + padding) * 90, .format = format};
        struct lk_fb_console a, b;
        memset(reference, 0xa5, sizeof(reference)); memset(cached, 0xa5, sizeof(cached));
        memset(&cache, 0xa5, sizeof(cache)); /* No dependence on zeroed scratch pixels. */
        assert(!lk_simplefb_bind(&a, &fb, reference + 16 + offset, fb.size, 1));
        assert(!lk_simplefb_bind(&b, &fb, cached + 16 + offset, fb.size, 1));
        assert(!b.glyph_cache && !lk_simplefb_set_glyph_cache(&b, &cache));
        for (unsigned int i = 0; i < 95; ++i) assert(!cache.ready[i]);
        lk_simplefb_begin(&a); lk_simplefb_begin(&b);
        const char *chunks[] = {"YukinoXNU", " Booted\n", ascii, "repeat ABC abc 0123\n", "\rZ\t!\xff\n"};
        for (unsigned int i = 0; i < sizeof(chunks) / sizeof(chunks[0]); ++i) {
            lk_simplefb_puts(chunks[i], &a); lk_simplefb_puts(chunks[i], &b);
            assert(!memcmp(reference, cached, sizeof(reference)));
            assert(a.row == b.row && a.column == b.column && a.dirty == b.dirty);
        }
        for (unsigned int i = 0; i < 95; ++i) assert(cache.ready[i]);
        assert(lk_simplefb_set_glyph_cache(&b, (struct lk_fb_glyph_cache *)(void *)cached) < 0);
        assert(!b.glyph_cache); /* A workspace must not overlap scanout bytes. */
        assert(!lk_simplefb_set_glyph_cache(&b, &cache));
        assert(!lk_simplefb_bind(&b, &fb, cached + 16 + offset, fb.size, 1) && !b.glyph_cache);
    }
}

static unsigned int presents;
static unsigned char snapshots[8][32*2*LK_FONT_HEIGHT*4];
static void record_present(void *context)
{
    struct lk_fb_console *console=context;
    assert(presents<8 && !console->dirty);
    memcpy(snapshots[presents++],(const void *)console->pixels,sizeof(snapshots[0]));
}

static void streaming(void)
{
    struct lk_framebuffer fb={.base=0x1000,.width=32,.height=2*LK_FONT_HEIGHT,.stride=128,
        .size=128*2*LK_FONT_HEIGHT,.format=LK_PIXEL_ARGB8888};
    unsigned char pixels[128*2*LK_FONT_HEIGHT];
    struct lk_fb_console console;
    assert(!lk_simplefb_bind(&console,&fb,pixels,sizeof(pixels),1));
    lk_simplefb_clear(&console);
    lk_simplefb_set_present(&console,record_present,&console);
    presents=0;
    lk_simplefb_puts("A",&console); assert(!presents); /* Fragment waits for its complete line. */
    lk_simplefb_puts("\nB\n",&console);
    assert(presents==2 && console.row==1 && console.column==0);
    assert(memcmp(snapshots[0],snapshots[1],LK_FONT_HEIGHT*128)); /* A then B visible, not one final batch. */
    assert(!memcmp(snapshots[1],pixels,sizeof(pixels)));
    lk_simplefb_puts("!",&console); assert(presents==2);
    lk_simplefb_flush(&console); assert(presents==3);
    lk_simplefb_flush(&console); assert(presents==3); /* No redundant clean frame. */
    lk_simplefb_puts("!!",&console); assert(presents==4); /* Soft wrap also publishes. */
    lk_simplefb_set_present(&console,0,0);
    lk_simplefb_puts("\n",&console); assert(presents==4);
    lk_log_init();
}

static void first_paint(void)
{
    struct lk_framebuffer fb={.base=0x1000,.width=32,.height=2*LK_FONT_HEIGHT,
        .stride=128,.size=128*2*LK_FONT_HEIGHT,.format=LK_PIXEL_ARGB8888};
    unsigned char pixels[128*2*LK_FONT_HEIGHT];
    memset(pixels,0xa5,sizeof(pixels));
    struct lk_fb_console console;
    assert(!lk_simplefb_bind(&console,&fb,pixels,sizeof(pixels),1));
    lk_simplefb_set_present(&console,record_present,&console);
    presents=0;
    lk_simplefb_begin(&console);
    for (unsigned int i=128*LK_FONT_HEIGHT;i<sizeof(pixels);++i) assert(pixels[i]==0xa5);
    lk_simplefb_puts("A\n",&console);
    assert(presents==1 && !console.clear_from && console.dirty);
    lk_simplefb_flush(&console); /* Publish the one-time background completion. */
    assert(presents==2 && !console.dirty);
    /* First frame reaches the panel before any store to the rest of the buffer. */
    for (unsigned int i=128*LK_FONT_HEIGHT;i<sizeof(pixels);++i) assert(snapshots[0][i]==0xa5);
    assert(!memcmp(snapshots[0],snapshots[1],128*LK_FONT_HEIGHT)); /* Banner survives background clear. */
    const unsigned char background[]={0x20,0x18,0x10,0xff};
    for (unsigned int i=128*LK_FONT_HEIGHT;i<sizeof(pixels);i+=4) assert(!memcmp(snapshots[1]+i,background,4));
    lk_simplefb_puts("B",&console); assert(presents==2);
    lk_simplefb_puts("",&console); assert(presents==2);
    lk_simplefb_puts("\n",&console); assert(presents==3); /* Line completion, not fragment completion. */
    lk_simplefb_begin(&console); lk_simplefb_clear(&console);
    assert(!console.clear_from); /* A full clear cancels deferred initialization. */
}

static void fragmented_log_line(void)
{
    struct lk_framebuffer fb={.base=0x1000,.width=32,.height=2*LK_FONT_HEIGHT,
        .stride=128,.size=128*2*LK_FONT_HEIGHT,.format=LK_PIXEL_ARGB8888};
    unsigned char pixels[128*2*LK_FONT_HEIGHT];
    struct lk_fb_console console;
    assert(!lk_simplefb_bind(&console,&fb,pixels,sizeof(pixels),1));
    lk_simplefb_clear(&console);
    lk_simplefb_set_present(&console,record_present,&console);
    presents=0;
    lk_log_init();
    assert(!lk_log_attach(lk_simplefb_puts,&console));
    lk_puts("A"); assert(!presents);
    lk_puts("B"); assert(!presents); /* A complete row assembled by two calls. */
    unsigned char expected[sizeof(pixels)]; memcpy(expected,pixels,sizeof(pixels));
    lk_puts("\n"); assert(presents==1);
    assert(!memcmp(snapshots[0],expected,sizeof(expected)));
    lk_puts("C"); assert(presents==1);
    lk_puts("\n"); assert(presents==2); /* Next line scrolls only once. */
    lk_log_init(); /* Detach the stack-backed sink. */
}

static lk_u64 fake_ticks;
static lk_u64 fake_clock(void) { return ++fake_ticks; }
static void delayed_present(void *context) { (void)context; fake_ticks+=10000; }
static void profiling(void)
{
    struct lk_framebuffer fb={.base=0x1000,.width=32,.height=2*LK_FONT_HEIGHT,
        .stride=128,.size=128*2*LK_FONT_HEIGHT,.format=LK_PIXEL_ARGB8888};
    unsigned char pixels[128*2*LK_FONT_HEIGHT];
    struct lk_fb_console console;
    assert(!lk_simplefb_bind(&console,&fb,pixels,sizeof(pixels),1));
    fake_ticks=0;
    lk_simplefb_set_clock(&console,fake_clock);
    lk_simplefb_set_present(&console,delayed_present,0);
    lk_simplefb_begin(&console);
    lk_simplefb_puts("A\nB\n",&console);
    assert(console.stats.present_calls==2 && console.stats.present_ticks==20002);
    assert(console.stats.clear_ticks==3 && console.stats.scroll_ticks==1);
    assert(console.stats.render_ticks>0 && console.stats.render_ticks<100);
    assert(!lk_simplefb_bind(&console,&fb,pixels,sizeof(pixels),1));
    assert(!console.ticks && !console.stats.render_ticks && !console.stats.present_calls);
}

static void horizontal_canvas(void)
{
    struct lk_framebuffer left={.base=0x1000,.width=629,.height=32,.stride=4896,
        .size=4896*32,.format=LK_PIXEL_ARGB8888};
    struct lk_framebuffer right=left, canvas;
    right.base+=(1220-629)*4;
    assert(!lk_simplefb_join_horizontal(&left,&right,1220,&canvas) && canvas.width==1220);
    unsigned char *memory=malloc(canvas.size+32); assert(memory);
    memset(memory,0xa5,canvas.size+32);
    struct lk_fb_console console;
    assert(!lk_simplefb_bind(&console,&canvas,memory+16,canvas.size,1));
    lk_simplefb_clear(&console);
    for (unsigned int i=0;i<50;++i) lk_simplefb_puts("!",&console);
    assert(!memcmp(memory+16+5*canvas.stride+(42*LK_FONT_WIDTH+7)*4,"\xff\xff\xff\xff",4)); /* Text crosses the half-screen seam. */
    assert(!memcmp(memory+16+1219*4,"\x20\x18\x10\xff",4)); /* Last physical column cleared. */
    for (unsigned int y=0;y<32;++y)
        for (unsigned int x=1220*4;x<canvas.stride;++x) assert(memory[16+y*canvas.stride+x]==0xa5);
    for (unsigned int i=0;i<16;++i) assert(memory[i]==0xa5 && memory[16+canvas.size+i]==0xa5);
    free(memory);
    canvas.base=0xdead;
    right.base+=4; assert(lk_simplefb_join_horizontal(&left,&right,1220,&canvas)<0 && canvas.base==0xdead);
    right=left; right.base+=(1220-629)*4; right.stride+=4;
    assert(lk_simplefb_join_horizontal(&left,&right,1220,&canvas)<0);
    right=left; right.base+=(1220-629)*4; right.format=LK_PIXEL_ABGR8888;
    assert(lk_simplefb_join_horizontal(&left,&right,1220,&canvas)<0);
    right=left; right.base+=(1220-629)*4;
    assert(lk_simplefb_join_horizontal(&left,&right,1300,&canvas)<0);
}

void lk_platform_puts(const char *text) { (void)text; }

static void preview(const char *path)
{
    struct lk_framebuffer fb={.base=0x1000,.width=640,.height=320,.stride=2576,.size=2576*320,.format=LK_PIXEL_ARGB8888};
    unsigned char *pixels=malloc(fb.size); assert(pixels);
    struct lk_fb_console console;
    lk_log_init(); lk_puts("YukinoXNU Booted\nEarly RAM log replay\n");
    assert(!lk_simplefb_bind(&console,&fb,pixels,fb.size,1)); lk_simplefb_clear(&console);
    assert(!lk_log_attach(lk_simplefb_puts,&console));
    lk_puts("simplefb console attached\nEL1 / EL2  FDT validated\n0123456789  0xFD91F000\nABCDEFGHIJKLMNOPQRSTUVWXYZ\nabcdefghijklmnopqrstuvwxyz\n[OK] stride checked; padding preserved\n");
    FILE *file=fopen(path,"wb"); assert(file);
    fprintf(file,"P6\n%u %u\n255\n",fb.width,fb.height);
    for (lk_u32 y=0;y<fb.height;++y) for (lk_u32 x=0;x<fb.width;++x) {
        unsigned char *p=pixels+y*fb.stride+x*4;
        unsigned char rgb[]={p[2],p[1],p[0]}; assert(fwrite(rgb,1,3,file)==3);
    }
    assert(!fclose(file)); lk_log_init(); free(pixels);
}

int main(int argc, char **argv)
{
    if (argc==3 && !strcmp(argv[1],"--inspect-fdt")) {
        FILE *file=fopen(argv[2],"rb"); assert(file);
        unsigned char *data=malloc(LK_FDT_MAX_SIZE+1); assert(data);
        size_t size=fread(data,1,LK_FDT_MAX_SIZE+1,file);
        assert(!ferror(file) && size<=LK_FDT_MAX_SIZE && !fclose(file));
        struct lk_fdt tree;
        assert(!lk_fdt_open(data,size,&tree));
        struct lk_framebuffer fb;
        struct mt6985_boot_framebuffer vendor;
        int generic=lk_simplefb_from_fdt(&tree,&fb);
        int corot=lk_device_framebuffer(&tree,&fb);
        int tag=mt6985_boot_framebuffer(&tree,&vendor);
        printf("simplefb=%d corot_framebuffer=%d videolfb=%d\n",generic,corot,tag);
        if (!tag) printf("vendor reservation [0x%llx,+0x%llx), panel=%.*s; mode not supplied by tag\n",
                (unsigned long long)vendor.base,(unsigned long long)vendor.size,
                (int)vendor.panel_name_size,vendor.panel_name);
        free(data); return 0;
    }
    if (argc==4 && !strcmp(argv[1],"--render")) {
        char text[LK_LOG_CAPACITY+1];
        FILE *file=fopen(argv[2],"rb"); assert(file);
        size_t length=fread(text,1,LK_LOG_CAPACITY,file); assert(!ferror(file));
        assert(!fclose(file)); text[length]=0;
        struct lk_framebuffer fb={.base=0x47000000,.width=320,.height=128,
            .stride=1296,.size=1296*128,.format=LK_PIXEL_ARGB8888};
        unsigned char *pixels=calloc(1,fb.size); assert(pixels);
        struct lk_fb_console console;
        assert(!lk_simplefb_bind(&console,&fb,pixels,fb.size,1));
        lk_simplefb_clear(&console); lk_simplefb_puts(text,&console);
        file=fopen(argv[3],"wb"); assert(file);
        assert(fwrite(pixels,1,fb.size,file)==fb.size); assert(!fclose(file));
        free(pixels); return 0;
    }
    if (argc==3 && (!strcmp(argv[1],"--dtb") || !strcmp(argv[1],"--overlap-dtb"))) {
        lk_u32 size=fixture(2,!strcmp(argv[1],"--dtb") ? 0x47000000 : 0x40080000,0);
        FILE *file=fopen(argv[2],"wb"); assert(file);
        assert(fwrite(blob,1,size,file)==size); assert(!fclose(file)); return 0;
    }
    if (argc==3 && !strcmp(argv[1],"--preview")) { preview(argv[2]); return 0; }
    assert(!bulk_fill_cases());
    metadata(); renderer(); glyph_cache_equivalence(); streaming(); first_paint(); fragmented_log_line(); profiling(); horizontal_canvas();
    puts("simplefb: cells, bounds, formats, stride guards, scaling, scroll and corot window passed");
    return 0;
}
