#include <platform/gic_probe.h>
#include <platform/gic_hw.h>
#include <lk/pmsg_diag.h>
#include <lk/terminal.h>
#include <lk/cpu.h>

static int emit(void *ctx, unsigned char stage, lk_u64 a, lk_u64 b, lk_u64 c, lk_u64 d)
{
    (void)ctx;
    lk_u64 p[4] = {a,b,c,d};
    return lk_pmsg_diag_emit_verified(stage, lk_cpu_ticks(), p, sizeof(p));
}
/* No recoverable probe fixup: an abort uses the fatal exception vector. */
static int read32(void *ctx, lk_u64 addr, lk_u32 *v)
{
    (void)ctx;
    *v = *(volatile const lk_u32 *)(lk_uptr)addr;
    return 0;
}
static int read_mpidr(void *ctx, lk_u64 *v)
{
    (void)ctx;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(*v));
    return 0;
}
int lk_platform_gic_probe_run(const struct lk_fdt *tree)
{
    /* The raw LK is position-independent and has no relocation pass.
     * Materialize callback addresses in registers at runtime; otherwise Clang
     * may lower the initializer to an absolute-pointer constant table. */
    lk_gic_hw_reader reader = read32;
    lk_gic_hw_mpidr_reader mrs = read_mpidr;
    lk_gic_hw_emitter emitter = emit;
    __asm__ volatile("" : "+r"(reader), "+r"(mrs), "+r"(emitter));
    const struct lk_gic_hw_io io = {reader, mrs, emitter, 0};
    struct lk_gic_hw h;
    if (lk_gic_hw_diagnose(tree, &io, &h)) lk_terminal_gic_refused();
    lk_terminal_gic_end();
}
