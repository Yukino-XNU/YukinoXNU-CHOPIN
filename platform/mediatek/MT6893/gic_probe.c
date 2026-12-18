#include <platform/gic_probe.h>
#include <platform/gic_runtime.h>
#include <lk/pmsg_diag.h>
#include <lk/terminal.h>
#include <lk/cpu.h>

int lk_platform_gic_probe_run(const struct lk_fdt *tree)
{
    lk_u64 p[4]={0,0,0,0};
    (void)lk_pmsg_diag_emit_verified(0x6C, lk_cpu_ticks(), p, sizeof(p));
    struct lk_gic_runtime g;
    int rc=lk_gic_runtime_parse(tree,&g);
    p[0]=(lk_u64)(long)rc; p[1]=g.distributor.base?g.distributor.base:0;
    p[2]=g.redistributors.base?g.redistributors.base:0; p[3]=g.cpus;
    (void)lk_pmsg_diag_emit_verified(0x6D, lk_cpu_ticks(), p, sizeof(p));
    if(rc) lk_terminal_gic_refused();
    lk_terminal_gic_end();
}
