/* Model-only harness: actual virt GICv3 MMIO, not CHOPIN MMIO or a fixture. */
#include <platform/gic_hw.h>
#include <platform/gic_runtime.h>

static lk_u64 be(const unsigned char *p, lk_u32 n)
{
    lk_u64 v=0; while(n--) v=(v<<8)|*p++; return v;
}
static int eq(const char *a,const char *b)
{ while(*a&&*a==*b){++a;++b;} return !*a&&!*b; }
struct cpus { struct lk_gic_runtime *r; int in_cpus,in_cpu,is_cpu,have_reg; lk_u64 reg; };
static int visit_cpu(const struct lk_fdt_event *e,void *p)
{
    struct cpus *c=p;
    if(e->type==LK_FDT_NODE_BEGIN) {
        if(e->depth==1 && eq(e->name,"cpus")) c->in_cpus=1;
        if(c->in_cpus && e->depth==2 && e->size>=4 && e->name[0]=='c' &&
           e->name[1]=='p' && e->name[2]=='u' && e->name[3]=='@') {
            c->in_cpu=1;c->is_cpu=0;c->have_reg=0;
        }
    } else if(e->type==LK_FDT_NODE_END) {
        if(c->in_cpu&&e->depth==2) {
            if(!c->is_cpu||!c->have_reg||c->r->cpus>=CHOPIN_MAX_CPUS) return -1;
            c->r->mpidr[c->r->cpus++]=c->reg;c->in_cpu=0;
        }
        if(c->in_cpus&&e->depth==1)c->in_cpus=0;
    } else if(c->in_cpu&&e->depth==2) {
        if(eq(e->name,"device_type")&&e->size==4&&eq((const char*)e->value,"cpu"))c->is_cpu=1;
        if(eq(e->name,"reg")) {
            if(c->have_reg||(e->size!=4&&e->size!=8)) return -1;
            c->reg=be(e->value,e->size);c->have_reg=1;
        }
    }
    return 0;
}
static lk_u64 sh(lk_u64 op,lk_u64 arg)
{
    register lk_u64 x0 __asm__("x0")=op;
    register lk_u64 x1 __asm__("x1")=arg;
    __asm__ volatile("hlt #0xf000" : "+r"(x0),"+r"(x1) :: "memory");
    return x0;
}
static void puts_sh(const char *s) { (void)sh(4,(lk_uptr)s); }
static void hex(lk_u64 v)
{
    char s[19]="0x0000000000000000";
    const char digits[]="0123456789abcdef";
    for(unsigned i=0;i<16;++i)s[17-i]=digits[(v>>(i*4))&15];
    puts_sh(s);
}
static _Noreturn void finish(int rc)
{
    if(rc){puts_sh("FAIL M21B QEMU GICv3 model rc=");hex((lk_u64)(long)rc);puts_sh("\n");}
    else puts_sh("PASS M21B QEMU GICv3 model\n");
    lk_u64 args[2]={0x20026,(lk_u64)(rc!=0)};
    (void)sh(0x20,(lk_uptr)args);
    for(;;)__asm__ volatile("wfe");
}
static int rd(void *ctx,lk_u64 a,lk_u32 *v)
{
    (void)ctx;
    *v=*(volatile const lk_u32 *)(lk_uptr)a;
    puts_sh("READ32 ");hex(a);puts_sh(" = ");hex(*v);puts_sh("\n");
    return 0;
}
_Noreturn void m21b_qemu_main(lk_u64 fdt)
{
    struct lk_fdt t; struct lk_gic_runtime r={0}; struct lk_gic_hw h;
    struct lk_memory_range ranges[4]; lk_u32 count=0; lk_u64 mpidr;
    if(!fdt||lk_fdt_open((const void*)(lk_uptr)fdt,LK_FDT_MAX_SIZE,&t))finish(1);
    /* Standard QEMU virt distributor address; actual reg bounds come from
     * QEMU-generated FDT. This code never uses the CHOPIN resource profile. */
    if(lk_fdt_root_resources(&t,"arm,gic-v3",0x08000000,ranges,4,&count)||count!=2)finish(2);
    r.distributor=ranges[0];r.redistributors=ranges[1];r.gicr_stride=0x20000;
    struct cpus c={.r=&r};
    if(lk_fdt_visit(&t,visit_cpu,&c)||r.cpus!=4)finish(3);
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    puts_sh("MPIDR ");hex(mpidr);puts_sh("\n");
    int rc=lk_gic_hw_scan(&r,rd,0,mpidr,&h);
    if(rc)finish(rc);
    puts_sh("GICR frames ");hex(h.frames);puts_sh(" matched offset ");hex(h.matched_offset);puts_sh("\n");
    if(h.version!=3||h.frames!=4||!h.last||!h.matched)finish(4);
    finish(0);
}
