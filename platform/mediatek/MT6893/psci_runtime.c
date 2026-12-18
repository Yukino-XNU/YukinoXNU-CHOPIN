#include <platform/psci_runtime.h>
#include <platform/gic_runtime.h>

struct pctx { int in_psci, depth, method; };
static int eq(const char *a,const char*b){while(*a&&*a==*b){++a;++b;}return *a==0&&*b==0;}
static int pvisit(const struct lk_fdt_event *e,void *op)
{
    struct pctx*c=op;
    if(e->type==LK_FDT_NODE_BEGIN){if(e->name&&eq(e->name,"psci")){c->in_psci=1;c->depth=(int)e->depth;}return 0;}
    if(e->type==LK_FDT_NODE_END){if(c->in_psci&&(int)e->depth<=c->depth)c->in_psci=0;return 0;}
    if(!c->in_psci||!e->name)return 0;
    if(eq(e->name,"method")&&e->size>=3){
        if(e->value[0]=='s'&&e->value[1]=='m'&&e->value[2]=='c')c->method=1;
        if(e->value[0]=='h'&&e->value[1]=='v'&&e->value[2]=='c')c->method=2;
    }
    return 0;
}
int lk_psci_runtime_parse(const struct lk_fdt *tree,struct lk_psci_info *out)
{
    if(!tree||!out)return -1;
    *out=(struct lk_psci_info){0};
    struct pctx c={0};
    if(lk_fdt_visit(tree,pvisit,&c))return -2;
    if(!c.in_psci && c.method==0)return -3;
    out->conduit=(lk_u32)c.method;
    out->compatible_10=1;
    struct lk_gic_runtime g;
    if(lk_gic_runtime_parse(tree,&g))return -4;
    out->cpus=g.cpus;
    for(lk_u32 i=0;i<g.cpus;i++)out->mpidr[i]=g.mpidr[i];
    return out->cpus?0:-5;
}
int lk_psci_query_version(const struct lk_psci_info *in,lk_psci_call call,
                          void *ctx,struct lk_psci_query *out)
{
    if(!in||!call||!out||in->cpus<1||in->cpus>8||!in->conduit)return -1;
    *out=(struct lk_psci_query){0};
    out->conduit=(int)in->conduit;
    lk_u64 v=call(ctx,PSCI_VERSION,0,0,0);
    if(v==~(lk_u64)0)return -2;
    if(((lk_u64)v>>16)==0)return -3;
    out->version=(lk_u64)v;
    lk_u64 f=call(ctx,PSCI_FEATURES,(lk_u64)PSCI_CPU_ON,0,0);
    if(f==~(lk_u64)0)return -4;
    out->features=(lk_u64)f;
    return 0;
}
int lk_psci_prepare_cpu_on(const struct lk_psci_info *in,lk_u32 idx,
                           lk_u64 entry,lk_u64 context_id,lk_u64 *args)
{
    if(!in||!args||idx>=in->cpus||!entry)return -1;
    args[0]=in->mpidr[idx];
    args[1]=entry;
    args[2]=context_id;
    return 0;
}
