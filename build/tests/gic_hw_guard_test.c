#include <platform/gic_hw.h>
#include <platform/gic_runtime.h>
#include <lk/pmsg_diag.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned passed, failed;
static void V(const char *name, int yes)
{ printf("%s %s\n", yes ? "PASS" : "FAIL", name); if (yes) ++passed; else ++failed; }

struct mock {
    struct lk_gic_runtime r;
    lk_u32 lo[16], hi[16], pidr, typer;
    lk_u64 off[16], mpidr;
    unsigned n, reads, emissions, mrs, fail_read, fail_emit, after_fail, bad_addr;
    int failure, real_ring;
};
static _Alignas(4) unsigned char ring[65536];
static void setup(struct mock *m, const struct lk_gic_runtime *r)
{
    memset(m, 0, sizeof(*m)); m->r = *r;
    m->n = r->cpus; m->pidr = 0x30; m->typer = 1; m->mpidr = r->mpidr[r->cpus-1];
    for (unsigned i=0; i<m->n; ++i) {
        m->hi[i] = (lk_u32)lk_gic_mpidr_affinity(r->mpidr[i]);
        m->off[i] = (lk_u64)i*r->gicr_stride;
    }
    m->lo[m->n-1] = 0x10;
}
static int read32(void *ctx, lk_u64 a, lk_u32 *v)
{
    struct mock *m=ctx;
    if(m->failure) ++m->after_fail;
    if (++m->reads == m->fail_read) { m->failure=1; return -1; }
    if(a==m->r.distributor.base+0xffe8) { *v=m->pidr; return 0; }
    if(a==m->r.distributor.base+4) { *v=m->typer; return 0; }
    for(unsigned i=0;i<m->n;i++) {
        if(a==m->r.redistributors.base+m->off[i]+8) { *v=m->lo[i]; return 0; }
        if(a==m->r.redistributors.base+m->off[i]+12) { *v=m->hi[i]; return 0; }
    }
    ++m->bad_addr; m->failure=1; return -1;
}
static int read_mpidr(void *ctx, lk_u64 *v)
{ struct mock *m=ctx; if(m->failure) ++m->after_fail; ++m->mrs; *v=m->mpidr; return 0; }
static int emit(void *ctx, unsigned char s, lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d)
{
    struct mock *m=ctx;
    if(m->failure) { if(s!=0x6f) ++m->after_fail; }
    if (++m->emissions==m->fail_emit) { m->failure=1; return -1; }
    if (m->real_ring) {
        lk_u64 p[4]={a,b,c,d};
        if(lk_pmsg_diag_emit_verified(s,m->emissions,p,sizeof(p))) { m->failure=1; return -1; }
    }
    return 0;
}
static int diag(const struct lk_fdt *t, struct mock *m, struct lk_gic_hw *h)
{ const struct lk_gic_hw_io io={read32,read_mpidr,emit,m}; return lk_gic_hw_diagnose(t,&io,h); }
static unsigned char *load(const char *p, long *n)
{
    FILE *f=fopen(p,"rb"); if(!f) return 0;
    if(fseek(f,0,SEEK_END)||(*n=ftell(f))<=0||fseek(f,0,SEEK_SET)) { fclose(f); return 0; }
    unsigned char *b=malloc((size_t)*n);
    if(!b||fread(b,1,(size_t)*n,f)!=(size_t)*n) { free(b); b=0; }
    fclose(f); return b;
}
int main(int argc,char **argv)
{
    long n; unsigned char *b=load(argc>1?argv[1]:"build/tests/fixtures/chopin-live.fdt",&n);
    struct lk_fdt t; struct lk_gic_runtime r;
    if(!b||lk_fdt_open(b,(lk_u64)n,&t)||lk_gic_runtime_parse(&t,&r)) return 2;
    struct mock m; struct lk_gic_hw h;
    V("Aff0/Aff1/Aff2/Aff3 packed, non-affinity bits dropped",lk_gic_mpidr_affinity(0x1280030405ull)==0x12030405ull);
    setup(&m,&r); V("eight frames, current affinity, Last", !diag(&t,&m,&h)&&h.frames==8&&h.matched&&h.last&&h.matched_offset==0xe0000&&m.reads==18&&m.bad_addr==0);
    unsigned total=m.emissions;
    V("real diagnostic path emits start, resources, CPU, MPIDR, reads, frame and completion",total==59&&m.mrs==1);
    setup(&m,&r); m.pidr=0x20; V("unsupported version stops at PIDR2",diag(&t,&m,&h)==-4&&m.reads==1);
    setup(&m,&r); m.lo[7]=0; V("missing Last refuses without success",diag(&t,&m,&h)!=0&&h.last==0);
    setup(&m,&r); m.n=16;
    for(unsigned i=0;i<16;i++){m.lo[i]=0;m.off[i]=i*0x20000ull;if(i>=8)m.hi[i]=0x10000+i;}
    V("missing Last across 16 complete frames reaches hard bound",lk_gic_hw_scan(&m.r,read32,&m,m.mpidr,&h)==-11&&m.reads==34&&m.bad_addr==0);
    setup(&m,&r); for(unsigned i=0;i<4;i++){lk_u32 swap=m.hi[i];m.hi[i]=m.hi[7-i];m.hi[7-i]=swap;}
    V("reordered redistributors match affinity, not CPU node order",!diag(&t,&m,&h)&&h.matched_offset==0);
    setup(&m,&r); m.lo[2]=0x10; V("early Last / incomplete FDT affinity refused",diag(&t,&m,&h)==-9&&m.reads==8);
    setup(&m,&r); m.hi[5]=m.hi[1]; V("duplicate non-current affinity refused",diag(&t,&m,&h)==-13&&m.reads==14);
    setup(&m,&r); m.mpidr=0x80010000ull; V("current CPU not in FDT refused before GIC reads",diag(&t,&m,&h)==-9&&m.reads==0);
    setup(&m,&r); m.hi[2]=0xf00; V("missing FDT affinity refused even if current matches",diag(&t,&m,&h)==-14);
    setup(&m,&r); m.lo[0]=2; for(unsigned i=1;i<m.n;i++)m.off[i]+=0x20000;
    V("mixed VLPIS stride uses accumulated offsets",!diag(&t,&m,&h)&&h.gicr_stride[0]==0x40000&&h.gicr_stride[1]==0x20000&&h.matched_offset==0x100000&&m.bad_addr==0);
    setup(&m,&r); for(unsigned i=0;i<m.n;i++){m.off[i]=i*0x40000ull;m.lo[i]|=2;}
    V("all VLPIS frames exactly fill CHOPIN range",!diag(&t,&m,&h)&&h.frames==8&&h.matched_offset==0x1c0000&&m.bad_addr==0);
    setup(&m,&r); m.r.redistributors.size=0x20000; m.lo[0]=2;
    V("VLPIS frame beyond range rejected",lk_gic_hw_scan(&m.r,read32,&m,m.mpidr,&h)==-10&&m.reads==4);
    setup(&m,&r); m.r.redistributors.size=0x20000;
    V("no Last and no next complete frame",lk_gic_hw_scan(&m.r,read32,&m,m.mpidr,&h)==-6&&m.reads==4&&m.bad_addr==0);
    setup(&m,&r); m.r.distributor.size=0xffe8;
    V("PIDR2 range too small before IO",lk_gic_hw_scan(&m.r,read32,&m,m.mpidr,&h)==-2&&m.reads==0);
    setup(&m,&r); m.r.redistributors.base=~(lk_u64)0-0xffff;
    V("overflow before IO",lk_gic_hw_scan(&m.r,read32,&m,m.mpidr,&h)==-2&&m.reads==0);
    setup(&m,&r); m.r.gicr_stride_explicit=1; m.lo[0]=2;
    V("explicit too-small stride refused",lk_gic_hw_scan(&m.r,read32,&m,m.mpidr,&h)==-10&&m.reads==4);
    int ok=1; for(unsigned i=1;i<=18;i++){setup(&m,&r);m.fail_read=i;if(!diag(&t,&m,&h)||m.reads!=i||m.after_fail)ok=0;}
    V("all 18 read failures halt subsequent reads",ok);
    ok=1; for(unsigned i=1;i<=total;i++){setup(&m,&r);m.fail_emit=i;if(!diag(&t,&m,&h)||m.emissions!=i||m.after_fail)ok=0;}
    V("every PMSG event failure stops before any further MRS/MMIO",ok);
    setup(&m,&r); m.fail_emit=1; V("initial BEGIN failure: zero MPIDR/MMIO",diag(&t,&m,&h)==-15&&!m.mrs&&!m.reads);
    setup(&m,&r); m.fail_emit=14; V("first MMIO BEGIN failure: zero GIC read",diag(&t,&m,&h)==-15&&!m.reads);
    setup(&m,&r); m.fail_emit=15; V("first MMIO RESULT failure: only one GIC read",diag(&t,&m,&h)==-15&&m.reads==1);
    setup(&m,&r); m.real_ring=1; memset(ring,0,sizeof(ring)); ((lk_u32*)ring)[0]=0x43474244u;
    int bound=lk_pmsg_diag_bind(ring,sizeof(ring),"host-m21b",1);
    int rc=diag(&t,&m,&h);
    V("actual PMSG verified backend with synthetic MMIO",!bound&&!rc&&m.reads==18&&lk_pmsg_diag_sequence()==total);
    lk_pmsg_diag_unbind(); setup(&m,&r);m.real_ring=1;
    V("unbound actual PMSG: zero hardware accesses",diag(&t,&m,&h)==-15&&!m.mrs&&!m.reads);
    free(b);printf("SUMMARY pass=%u fail=%u\n",passed,failed);return failed?1:0;
}
