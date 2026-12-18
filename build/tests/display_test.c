#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <platform/display.h>
#include <lk/log.h>

#ifdef LK_DEBUG
void lk_platform_puts(const char *text) { (void)text; assert(!"debug MMIO trace must not call the console"); }
#endif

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

enum { WRONG_BASE=1, SHORT_REG=2, DISABLED_NODE=4, DUP_NODE=8,
       WRONG_COMPATIBLE=16, WRONG_ROOT_CELLS=32, NO_REG=64, BAD_STRINGS=128,
       ONE_CELL=256, NESTED_NODE=512, ZERO_SIZE=1024, RIGHT_OVL=2048 };

static unsigned int fixture(unsigned int flags)
{
    used = strings_used = 0;
    memset(structure,0,sizeof(structure)); memset(strings,0,sizeof(strings)); memset(blob,0,sizeof(blob));
    begin(""); number("#address-cells",flags & (WRONG_ROOT_CELLS|ONE_CELL) ? 1 : 2);
    number("#size-cells",flags & ONE_CELL ? 1 : 2);
    if (flags & NESTED_NODE) begin("bus");
    const char *names[]={"ovl@14402000","dsi@1400d000","mutex@14001000"};
    const char *compat[]={"mediatek,mt6985-disp-ovl","mediatek,mt6985-dsi","mediatek,mt6985-disp-mutex"};
    const lk_u32 bases[]={0x14402000,0x1400d000,0x14001000};
    for (unsigned int n=0;n<(flags&(DUP_NODE|RIGHT_OVL) ? 4U : 3U);++n) {
        unsigned int i=n%3; begin(names[i]);
        const char *s=flags&WRONG_COMPATIBLE ? "other" : compat[i];
        prop("compatible",s,strlen(s)+1-(!!(flags&BAD_STRINGS)));
        unsigned char regs[64]={0};
        unsigned int stride=flags&ONE_CELL ? 8 : 16;
        for (unsigned int j=0;j<(i==2 ? 4U : 1U);++j) {
            lk_u32 base=n==3 && (flags&RIGHT_OVL) ? 0x14602000 : bases[i];
            write32(regs+j*stride+(stride==8 ? 0 : 4),base+j*0x200000+(flags&WRONG_BASE ? 4 : 0));
            write32(regs+j*stride+(stride==8 ? 4 : 12),flags&ZERO_SIZE ? 0 : flags&SHORT_REG ? 4 : 0x1000);
        }
        if (!(flags&NO_REG)) prop("reg",regs,(i==2 ? 4 : 1)*stride);
        if (flags&DISABLED_NODE) prop("status","disabled",9);
        emit(2);
    }
    if (flags & NESTED_NODE) emit(2);
    emit(2); emit(9);
    unsigned int strings_offset=56+used;
    write32(blob,0xd00dfeed); write32(blob+4,strings_offset+strings_used);
    write32(blob+8,56); write32(blob+12,strings_offset); write32(blob+16,40);
    write32(blob+20,17); write32(blob+24,16); write32(blob+32,strings_used); write32(blob+36,used);
    memcpy(blob+56,structure,used); memcpy(blob+strings_offset,strings,strings_used);
    return strings_offset+strings_used;
}

/* Fake MMIO banks with canaries; no host test touches physical device memory. */
static lk_u32 words[7][1026], saved[7][1026];
static struct mt6985_display_view view;
static lk_u32 completion_irq;
static int frame_armed, acknowledge_stuck;
static const struct lk_memory_range reservation={0xfd91f000,0x26e0000};
#define O(off) words[0][1+(off)/4]
#define D(off) words[1][1+(off)/4]
#define M(off) words[2][1+(off)/4]
#define V(off) words[3][1+(off)/4]
#define S(off) words[4][1+(off)/4]
#define T(off) words[5][1+(off)/4]
#define R(off) words[6][1+(off)/4]

lk_u32 mt6985_display_test_read(volatile lk_u32 *base, lk_u32 offset)
{
    if (base==view.dsi && offset==0xc && frame_armed && D(0)==1) {
        for (unsigned int id=0;id<10;++id)
            if (M(0x20+id*0x20)==1 && V(0x20+id*0x20)==1) {
                int side = S(0x30+id*0x20) || S(0x34+id*0x20);
                if (!side || (S(0x20+id*0x20)==1 && T(0x20+id*0x20)==1)) { D(0xc)|=completion_irq; frame_armed=0; }
                else D(0xc)|=1U<<31;
            }
    }
    return base[offset/4];
}

void mt6985_display_test_write(volatile lk_u32 *base, lk_u32 offset, lk_u32 value)
{
    if (base==view.dsi && offset==0xc) {
        if (!acknowledge_stuck) D(0xc) &= value; /* W0C, not normal RAM semantics. */
        return;
    }
    if (base==view.dsi && offset==0) frame_armed = !!(value & 1);
    base[offset/4] = value;
}

static void setup(void)
{
    memset(words,0,sizeof(words));
    completion_irq=0x10; frame_armed=acknowledge_stuck=0;
    for (unsigned int i=0;i<7;++i) { words[i][0]=0x12345678; words[i][1025]=0x87654321; }
    view=(struct mt6985_display_view){words[0]+1,words[1]+1,words[2]+1,words[3]+1,words[4]+1,words[5]+1,words[6]+1};
    O(0xc)=1; O(0x2c)=1; O(0x20)=O(0x38)=(2712U<<16)|1220;
    O(0x30)=0x21ff; O(0x44)=4992; O(0xf40)=0xfd91f000; O(0xc0)=1;
    D(0x10)=2; D(0x60)=0x400700aa; D(0x6c)=5;
    M(0x30)=1U<<20; V(0x30)=1;
}

static void corot_handoff(void)
{
    /* CRC32 7a23d33d, user-tested 86d6605: replay of original boot state,
     * not invented full-panel geometry. Lower and upper planes differ.
     */
    setup();
    O(0xc)=0xe00001; O(0x2c)=3; O(0x24)=0x07000001;
    O(0x20)=O(0x38)=O(0x58)=0x0a980275;
    O(0x40)=O(0x60)=0x100000;
    O(0x50)=0x21ff; O(0x64)=4880; O(0xe0)=1; O(0xf60)=0xfe612000;
    D(0)=1; D(0xc)=4; D(0x10)=0; D(0x18)=0x1023c;
    D(0x1c)=0x2c0504c4; D(0x38)=0x0a980197;
    D(0x60)=0x8001; D(0x6c)=0x50000; D(0x104)=0x1f1f01; D(0xd00)=0x002c3909;
    M(0x30)=0xbc7423ff; V(0x30)=0x8007;
}

static void refuse(void)
{
    struct mt6985_display_scanout s;
    memcpy(saved,words,sizeof(words));
    assert(mt6985_display_capture(&view,&reservation,&s)<0 && !s.valid);
    assert(!memcmp(saved,words,sizeof(words)));
}

static void dual_canvas(void)
{
    corot_handoff();
    S(0x30)=0x9c6083ff; S(0x34)=M(0x34)=3; T(0x30)=0x8007;
    memcpy(words[6],words[0],sizeof(words[6]));
    /* Modeled right OVL source layout; this address has not yet been read
     * from the real boot state. The live implementation must validate it.
     */
    R(0xf60)=0xfe612000+(1220-629)*4;
}

int main(int argc,char **argv)
{
    struct lk_fdt tree;
    struct mt6985_display_resources resources;
    if (argc==2) {
        FILE *file=fopen(argv[1],"rb"); assert(file);
        unsigned char *data=malloc(LK_FDT_MAX_SIZE+1); assert(data);
        size_t size=fread(data,1,LK_FDT_MAX_SIZE+1,file);
        assert(!ferror(file) && size<=LK_FDT_MAX_SIZE && !fclose(file));
        assert(!lk_fdt_open(data,size,&tree));
        assert(!mt6985_display_resources(&tree,&resources));
        printf("Offline display resources: OVL=%llx DSI=%llx mutex=%llx OVL-mutex=%llx side-OVL=%llx\n",
            (unsigned long long)resources.ovl.base,(unsigned long long)resources.dsi.base,
            (unsigned long long)resources.mutex.base,(unsigned long long)resources.ovl_mutex.base,
            (unsigned long long)resources.side_ovl.base);
        free(data); return 0;
    }
    unsigned int size=fixture(0); assert(!lk_fdt_open(blob,size,&tree));
    assert(!mt6985_display_resources(&tree,&resources));
    assert(resources.ovl.base==0x14402000 && resources.dsi.base==0x1400d000 &&
           resources.mutex.base==0x14001000 && resources.ovl_mutex.base==0x14401000 &&
           resources.side_mutex.base==0x14201000 && resources.side_ovl_mutex.base==0x14601000);
    size=fixture(RIGHT_OVL); assert(!lk_fdt_open(blob,size,&tree));
    assert(!mt6985_display_resources(&tree,&resources) && resources.side_ovl.base==0x14602000);
    for (unsigned int flag=1;flag<=BAD_STRINGS;flag<<=1) {
        size=fixture(flag); assert(!lk_fdt_open(blob,size,&tree));
        assert(mt6985_display_resources(&tree,&resources)<0);
    }
    struct lk_memory_range regs[4], original[4];
    lk_u32 count;
    for (unsigned int flags=0;flags<=ONE_CELL;flags+=ONE_CELL) {
        size=fixture(flags); assert(!lk_fdt_open(blob,size,&tree));
        assert(!lk_fdt_root_resources(&tree,"mediatek,mt6985-disp-mutex",0x14001000,regs,4,&count));
        assert(count==4 && regs[2].base==0x14401000 && regs[2].size==0x1000);
        memcpy(original,regs,sizeof(regs));
        assert(lk_fdt_root_resources(&tree,"mediatek,mt6985-disp-mutex",0x14001000,regs,3,&count)==-1);
        assert(!count && !memcmp(regs,original,sizeof(regs)));
        assert(lk_fdt_root_resources(&tree,"mediatek,mt6985-disp-mutex",0x14001004,regs,4,&count)==-2);
        assert(!count && !memcmp(regs,original,sizeof(regs)));
        struct lk_memory_range batch[3][4], unchanged[3][4];
        memset(batch,0xa5,sizeof(batch)); memcpy(unchanged,batch,sizeof(batch));
        struct lk_fdt_resource_request requests[] = {
            {.compatible="mediatek,mt6985-disp-ovl",.first_address=0x14402000,.ranges=batch[0],.capacity=4},
            {.compatible="mediatek,mt6985-disp-mutex",.first_address=0x14001000,.ranges=batch[1],.capacity=3},
            {.compatible="mediatek,mt6985-dsi",.first_address=0x1400d004,.ranges=batch[2],.capacity=4},
        };
        assert(lk_fdt_root_resources_many(&tree,requests,3)<0);
        assert(!memcmp(batch,unchanged,sizeof(batch)) && !requests[0].count && !requests[1].count && !requests[2].count);
        requests[1].capacity=4;
        assert(!lk_fdt_root_resources_many(&tree,requests,3));
        assert(!requests[0].status && requests[0].count==1 && batch[0][0].base==0x14402000);
        assert(!requests[1].status && requests[1].count==4 && batch[1][2].base==0x14401000);
        assert(requests[2].status==-2 && !requests[2].count && !memcmp(batch[2],unchanged[2],sizeof(batch[2])));
    }
    const unsigned int invalid[]={NESTED_NODE,ZERO_SIZE,DUP_NODE};
    for (unsigned int i=0;i<sizeof(invalid)/sizeof(invalid[0]);++i) {
        size=fixture(invalid[i]); assert(!lk_fdt_open(blob,size,&tree));
        assert(lk_fdt_root_resources(&tree,"mediatek,mt6985-disp-ovl",0x14402000,regs,4,&count)<0);
        assert(!count && !memcmp(regs,original,sizeof(regs)));
    }
    struct mt6985_display_scanout s;
    setup(); memcpy(saved,words,sizeof(words));
#ifdef LK_DEBUG
    lk_log_init(); mt6985_display_debug_dump(&view);
    assert(!lk_log_record.dropped && lk_log_record.length < LK_LOG_CAPACITY - 3000);
    assert(!memcmp(saved,words,sizeof(words)));
    printf("Read-only display trace: %u bytes, remaining capacity %u\n", lk_log_record.length,
           LK_LOG_CAPACITY - lk_log_record.length);
#else
    unsigned int ignored = 0; lk_debug_event("disabled", ++ignored); assert(!ignored);
#endif
    assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(!memcmp(saved,words,sizeof(words)) && s.valid && s.layer==0 && s.mutex_id==0);
    assert(s.framebuffer.base==reservation.base && s.framebuffer.stride==4992 &&
           s.framebuffer.size==4992ULL*2712 && s.framebuffer.format==LK_PIXEL_ARGB8888);
    for (unsigned int fmt=2;fmt<=3;++fmt) for (unsigned int swap=0;swap<=1;++swap) {
        setup(); O(0x30)=fmt<<12|swap<<24|0x1ff;
        assert(!mt6985_display_capture(&view,&reservation,&s));
        assert(s.framebuffer.format==(fmt==2 ? (swap ? LK_PIXEL_ABGR8888 : LK_PIXEL_ARGB8888) :
                                                            (swap ? LK_PIXEL_BGRA8888 : LK_PIXEL_RGBA8888)));
    }
    corot_handoff(); memcpy(saved,words,sizeof(words));
    assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(!memcmp(saved,words,sizeof(words)) && s.layer==1 && s.mutex_id==0);
    assert(s.framebuffer.base==0xfe612000 && s.framebuffer.width==629 && s.framebuffer.height==2712 &&
           s.framebuffer.stride==4880 && s.framebuffer.size==4880ULL*2712 &&
           s.framebuffer.format==LK_PIXEL_ARGB8888);
    assert(!mt6985_display_present(&s) && s.irq_before==4 && s.irq_after==0x14);
    saved[1][1+0xc/4]=0x14; saved[2][1+0x20/4]=saved[3][1+0x20/4]=1;
    assert(!memcmp(saved,words,sizeof(words))); /* CON_CTRL stays 0; no EN readback requirement. */
#ifdef LK_DEBUG
    memcpy(saved,words,sizeof(words)); mt6985_display_debug_submission(&s);
    assert(!memcmp(saved,words,sizeof(words)) && !lk_log_record.dropped);
    assert(lk_log_record.length < LK_LOG_CAPACITY - 3000);
#endif
    /* Companion state is a modeled dual-pipe case, not a claim that the
     * still-unread right banks of the real phone contain these module masks.
     * Missing either companion EN makes the fixture stay busy.
     */
    corot_handoff(); S(0x30)=1U<<18; T(0x30)=0x8007;
    M(8)=V(8)=S(8)=T(8)=1;
    assert(!mt6985_display_capture(&view,&reservation,&s) && s.side_active);
    memcpy(saved,words,sizeof(words));
    assert(!mt6985_display_present(&s) && s.irq_after==0x14);
    saved[1][1+0xc/4]=0x14;
    for (unsigned int bank=2;bank<6;++bank) {
        saved[bank][1+0x20/4]=1; saved[bank][1+8/4]=0;
    }
    assert(!memcmp(saved,words,sizeof(words))); /* CFG=0 + four ENs; module/SOF preserved. */
    corot_handoff(); S(0x30)=1U<<18; refuse(); /* Incomplete companion configuration. */
    corot_handoff(); S(0x30)=1U<<18; T(0x30)=0x8007; S(0x2c)=1; refuse();
    corot_handoff(); S(0x30)=1U<<18; T(0x30)=0x8007; T(0x2c)=0xc0; refuse();
    corot_handoff(); S(0x34)=1; T(0x34)=1;
    assert(!mt6985_display_capture(&view,&reservation,&s) && s.side_active);
    assert(!mt6985_display_present(&s)); /* MOD1-only configured companion. */
    corot_handoff(); S(0x30)=1U<<18; T(0x30)=0x8007;
    assert(!mt6985_display_capture(&view,&reservation,&s));
    T(0x30)^=2; memcpy(saved,words,sizeof(words));
    assert(mt6985_display_present(&s)==-3 && s.refusal==MT6985_DISPLAY_CHANGED);
    assert(!memcmp(saved,words,sizeof(words)));
    dual_canvas(); assert(!mt6985_display_capture(&view,&reservation,&s));
    struct lk_framebuffer canvas;
    memcpy(saved,words,sizeof(words));
#ifdef LK_DEBUG
    lk_log_init(); mt6985_display_debug_dump(&view);
#endif
    assert(!mt6985_display_canvas(&s,1220,2712,&canvas));
    assert(!memcmp(saved,words,sizeof(words)) && s.canvas_valid && canvas.width==1220 &&
           s.framebuffer.width==629 && canvas.base==0xfe612000 && canvas.stride==4880);
    assert(!mt6985_display_present(&s));
#ifdef LK_DEBUG
    mt6985_display_debug_submission(&s);
    assert(!lk_log_record.dropped && lk_log_record.length < LK_LOG_CAPACITY-3000);
#endif
    dual_canvas(); assert(!mt6985_display_capture(&view,&reservation,&s));
    R(0xf60)+=4; canvas.base=0x1234;
    assert(mt6985_display_canvas(&s,1220,2712,&canvas)<0 && !s.canvas_valid && canvas.base==0x1234);
    dual_canvas(); assert(!mt6985_display_capture(&view,&reservation,&s));
    R(0x64)+=4; assert(mt6985_display_canvas(&s,1220,2712,&canvas)<0);
    dual_canvas(); assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(!mt6985_display_canvas(&s,1220,2712,&canvas));
    R(0xf60)+=4; memcpy(saved,words,sizeof(words));
    assert(mt6985_display_present(&s)<0 && !memcmp(saved,words,sizeof(words)));
    corot_handoff(); assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(mt6985_display_canvas(&s,1220,2712,&canvas)==-2);
    corot_handoff(); completion_irq=0;
    assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(mt6985_display_present(&s)==-5 && s.irq_after==4 && s.refusal==MT6985_DISPLAY_FRAME_UNCONFIRMED);
    corot_handoff(); completion_irq=2;
    assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(mt6985_display_present(&s)==-5 && s.irq_after==6); /* CMD_DONE alone is not a frame. */
    corot_handoff(); D(0xc)|=0x10;
    assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(!mt6985_display_present(&s) && s.irq_before==0x14 && s.irq_after==0x14);
    /* Clearing stale completion must not manufacture success when no new frame arrives. */
    completion_irq=0;
    assert(mt6985_display_present(&s)==-5 && s.irq_after==4);
    corot_handoff(); D(0xc)=0x116; acknowledge_stuck=1;
    assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(mt6985_display_present(&s)==-5 && D(0xc)==0x116 && !frame_armed);
    /* Many lines, including a complete log replay: each requires a new IRQ,
     * preserves TE/unrelated flags and accepts only our CFG changes.
     */
    dual_canvas(); M(8)=V(8)=S(8)=T(8)=1; D(0xc)=0x116;
    assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(!mt6985_display_canvas(&s,1220,2712,&canvas));
#ifdef LK_DEBUG
    lk_log_init();
#endif
    for (unsigned int line=0;line<200;++line) {
        assert(!mt6985_display_present(&s) && s.irq_after==0x114);
        /* Hardware consumes mutex EN after a single-frame trigger. */
        M(0x20)=V(0x20)=S(0x20)=T(0x20)=0;
    }
    assert(M(0x30)==0xbc7423ff && R(0xf60)==0xfe612000+(1220-629)*4);
#ifdef LK_DEBUG
    assert(!lk_log_record.length && !lk_log_record.dropped); /* No per-line debug flood. */
#endif
    corot_handoff(); completion_irq=0x80000010;
    assert(!mt6985_display_capture(&view,&reservation,&s));
    assert(mt6985_display_present(&s)==-4 && s.irq_after==0x80000014);
    corot_handoff(); D(0x18)&=~0x3c; refuse();
    corot_handoff(); D(0x104)|=2; refuse();
    corot_handoff(); D(0x104)|=4; refuse();
    corot_handoff(); D(0x104)&=~1U; refuse();
    corot_handoff(); D(0xd00)=0; refuse();
    corot_handoff(); D(0x60)|=0x10000; refuse();
    corot_handoff(); D(0x10)=1; refuse();
    corot_handoff(); D(0x10)=4; refuse();
    corot_handoff(); O(0x5c)=1; refuse();
    corot_handoff(); O(0x24)|=32; refuse();
    corot_handoff(); O(0xf60)=0x47000000; refuse();
    corot_handoff(); O(0x2c)=7; refuse();
    /* Independently reject unsupported scanout layouts and missing path state. */
    const unsigned int bits[]={9,10,11,20,21,22,23,25,27,28,29,30,31};
    for (unsigned int i=0;i<sizeof(bits)/sizeof(bits[0]);++i) { setup(); O(0x30)|=1U<<bits[i]; refuse(); }
    setup(); O(0xc)=0; refuse(); setup(); O(0x2c)=3; refuse(); setup(); O(0x324)=1; refuse();
    setup(); O(0x24)=16; refuse(); setup(); O(0x3c)=1; refuse(); setup(); O(0x4c)=1; refuse();
    setup(); O(0x20)--; refuse(); setup(); O(0x2d0)=1; refuse(); setup(); O(0xc0)=0; refuse();
    setup(); O(0x30)&=~255U; refuse(); setup(); O(0x44)=1220; refuse();
    setup(); O(0xf40)=0x47000000; refuse(); setup(); O(0xf4c)=1; refuse();
    setup(); D(0x10)=0; refuse(); setup(); D(0x10)|=16; refuse(); setup(); D(0x14)=1; refuse();
    setup(); M(0x30)=0; refuse(); setup(); M(0x2c)=1; refuse();
    setup(); M(0x50)=1U<<20; V(0x50)=1; refuse();
    setup(); O(0x2c)=2; O(0x50)=O(0x30); O(0x58)=O(0x38); O(0x64)=O(0x44);
    O(0xf60)=O(0xf40); O(0xe0)=1; M(0x30)=V(0x30)=0; M(0x150)=1U<<20; V(0x150)=1;
    assert(!mt6985_display_capture(&view,&reservation,&s) && s.layer==1 && s.mutex_id==9);
    assert(!mt6985_display_present(&s) && M(0x140)==1 && V(0x140)==1);
    setup(); assert(!mt6985_display_capture(&view,&reservation,&s));
    memcpy(saved,words,sizeof(words));
    assert(!mt6985_display_present(&s));
    saved[1][1]=1; saved[1][1+0xd00/4]=0x002c3909; saved[1][1+0x60/4]=0x40008001;
    saved[1][1+0xc/4]=0x10; /* Simulated hardware frame completion. */
    saved[1][1+0x6c/4]=0x10005; saved[2][1+0x20/4]=saved[3][1+0x20/4]=1;
    assert(!memcmp(saved,words,sizeof(words)));
    setup(); assert(!mt6985_display_capture(&view,&reservation,&s)); D(0xc)=1U<<31;
    memcpy(saved,words,sizeof(words)); assert(mt6985_display_present(&s)==-4 && s.refusal==MT6985_DISPLAY_BUSY);
    assert(!memcmp(saved,words,sizeof(words)));
    setup(); assert(!mt6985_display_capture(&view,&reservation,&s)); O(0x44)+=4;
    memcpy(saved,words,sizeof(words)); assert(mt6985_display_present(&s)<0);
    assert(!memcmp(saved,words,sizeof(words)));
    setup(); assert(!mt6985_display_capture(&view,&reservation,&s)); D(0)=2;
    memcpy(saved,words,sizeof(words)); assert(mt6985_display_present(&s)<0);
    assert(!memcmp(saved,words,sizeof(words)));
    assert(mt6985_display_capture(NULL,&reservation,&s)<0 && !s.valid);
    assert(mt6985_display_present(NULL)<0);
    puts("MT6985 display: resource guards, scanout decoding, unsupported modes refused, bounded submission and write guards passed");
    return 0;
}
