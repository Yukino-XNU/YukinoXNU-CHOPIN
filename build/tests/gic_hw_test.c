#include <platform/gic_hw.h>
#include <platform/gic_runtime.h>
#include <lk/fdt.h>
#include <stdio.h>
#include <stdlib.h>
static unsigned p,f;
static void V(const char*n,int ok){if(ok){++p;printf("PASS  %s\n",n);}else{++f;printf("FAIL  %s\n",n);}}
static int rd(void*ctx,lk_u64 a,lk_u32*v)
{
    const struct lk_gic_runtime *r=ctx;
    if(a==r->distributor.base+0xffe8){*v=0x30;return 0;}
    if(a==r->distributor.base+4){*v=1;return 0;}
    for(lk_u32 i=0;i<r->cpus;i++){
        lk_u64 base=r->redistributors.base+(lk_u64)i*r->gicr_stride;
        if(a==base+8){*v=(i==r->cpus-1)?0x10u:0u;return 0;}
        if(a==base+12){*v=(lk_u32)lk_gic_mpidr_affinity(r->mpidr[i]);return 0;}
    }
    return -1;
}
int main(int argc,char**argv)
{
    const char*pth=argc>1?argv[1]:"build/tests/fixtures/chopin-live.fdt";
    FILE*fp=fopen(pth,"rb");if(!fp)return 2;
    if(fseek(fp,0,SEEK_END)){fclose(fp);return 2;}
    long n=ftell(fp);if(n<=0||fseek(fp,0,SEEK_SET)){fclose(fp);return 2;}
    unsigned char*b=malloc((size_t)n);if(!b){fclose(fp);return 2;}
    if(fread(b,1,(size_t)n,fp)!=(size_t)n){fclose(fp);free(b);return 2;}fclose(fp);
    struct lk_fdt t;struct lk_gic_hw h;struct lk_gic_runtime r;
    if(lk_fdt_open(b,(lk_u64)n,&t)||lk_gic_runtime_parse(&t,&r)){free(b);return 2;}
    lk_u64 mpidr=r.mpidr[r.cpus-1];
    int rc=lk_gic_hw_probe(&t,rd,&r,mpidr,&h);
    V("GIC hardware probe",rc==0);
    V("PIDR2 GICv3",h.version==3);
    V("MPIDR last declared CPU matched",h.matched&&h.matched_offset==(lk_u64)(r.cpus-1)*r.gicr_stride);
    V("affinity normalized",h.matched_affinity==r.cpu_reg[r.cpus-1]);
    printf("SUMMARY pass=%u fail=%u\n",p,f);free(b);return f?1:0;
}
