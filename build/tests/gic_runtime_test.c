#include <platform/gic_runtime.h>
#include <lk/fdt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned pass, fail;
static void V(const char *n,int ok){if(ok){++pass;printf("PASS  %s\n",n);}else{++fail;printf("FAIL  %s\n",n);}}
int main(int argc,char **argv)
{
    const char *path = argc > 1 ? argv[1] : "build/tests/fixtures/chopin-live.fdt";
    FILE *f=fopen(path,"rb"); if(!f){perror(path);return 2;}
    fseek(f,0,SEEK_END); long n=ftell(f); rewind(f);
    unsigned char *b=malloc((size_t)n); if(!b){fclose(f);return 2;}
    if(fread(b,1,(size_t)n,f)!=(size_t)n){fclose(f);free(b);return 2;} fclose(f);
    struct lk_fdt t; struct lk_gic_runtime g;
    int rc=lk_fdt_open(b,(lk_u64)n,&t);
    V("provided FDT opens",rc==0);
    rc=lk_gic_runtime_parse(&t,&g);
    printf("parse rc=%d cpus=%u gicd=%llx/%llx gicr=%llx/%llx\n",rc,g.cpus,
           (unsigned long long)g.distributor.base,(unsigned long long)g.distributor.size,
           (unsigned long long)g.redistributors.base,(unsigned long long)g.redistributors.size);
    for(unsigned qi=0; qi<g.cpus; ++qi) printf("DBG cpu %u reg=%x mpidr=%llx\n", qi, g.cpu_reg[qi], (unsigned long long)g.mpidr[qi]);
    V("GICv3 resources and 8 CPUs parse",rc==0 && g.cpus==8);
    V("GICD exact range",g.distributor.base==CHOPIN_GICD_BASE && g.distributor.size==CHOPIN_GICD_SIZE);
    V("GICR exact range",g.redistributors.base==CHOPIN_GICR_BASE && g.redistributors.size==CHOPIN_GICR_SIZE);
    V("version recognized",g.version==3);
    int unique=(g.cpus==8);
    for(unsigned i=0;i<g.cpus;i++) for(unsigned j=0;j<i;j++) if(g.mpidr[i]==g.mpidr[j])unique=0;
    V("affinity unique",unique);
    V("validate accepts",lk_gic_runtime_validate(&g)==0);
    struct lk_gic_runtime bad=g; bad.distributor.size=0x20000;
    V("bad GICD rejected",lk_gic_runtime_validate(&bad)!=0);
    bad=g; bad.mpidr[1]=bad.mpidr[0];
    V("duplicate affinity rejected",lk_gic_runtime_validate(&bad)!=0);
    bad=g; bad.redistributors.size=0x10000;
    V("GICR too small rejected",lk_gic_runtime_validate(&bad)!=0);
    bad=g; bad.cpus=9;
    V("too many CPUs rejected",lk_gic_runtime_validate(&bad)!=0);
    free(b);
    printf("SUMMARY pass=%u fail=%u\n",pass,fail); return fail?1:0;
}
