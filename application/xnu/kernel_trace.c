#include <pexpert/pexpert.h>
#include <lk/xnu_trace.h>
#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

/* The original boot-args page, including our sidecar, remains reserved. Apple's
 * later const_boot_args copy contains only the public 736-byte structure. */
static volatile lk_u64 *trace;
/* The fatal assembly vector must not dereference boot_args or the bad stack. */
volatile lk_u64 yukino_trace_fault_capsule[2];
extern const unsigned char yukino_trace_vectors[];
static lk_u64 saved_vbar;
static int fault_vectors_active;

int yukino_trace_active(void)
{
    return yukino_trace_fault_capsule[0] != 0;
}

void yukino_trace_values(unsigned stage, lk_u64 a, lk_u64 b, lk_u64 c)
{
    void (*callback)(lk_u64, lk_u64, lk_u64, lk_u64) =
        (void *)(lk_uptr)yukino_trace_fault_capsule[0];
    if (callback) callback(stage, a, b, c);
}

/* AT checks translation, permissions and MAIR attributes without issuing a
 * load/store to the device. PAR uses a 4 KiB PA field even for 16 KiB pages. */
int yukino_trace_translation(lk_u64 va, lk_u64 pa, unsigned attributes, int write)
{
    lk_u64 par;
    if (write) __asm__ volatile("at s1e1w, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    else __asm__ volatile("at s1e1r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    const lk_u64 mask = 0x000ffffffffff000ULL;
    if ((par & 1) || (par & mask) != (pa & mask) ||
        (attributes <= 255 && (par >> 56) != attributes)) {
        yukino_trace_values(0xfc, va, pa, par);
        return -1;
    }
    return 0;
}

void yukino_trace_fault_enter(void)
{
    if (!yukino_trace_active() || fault_vectors_active) return;
    __asm__ volatile("mrs %0, vbar_el1" : "=r"(saved_vbar));
    __asm__ volatile("msr vbar_el1, %0\n\tisb" :: "r"(yukino_trace_vectors) : "memory");
    fault_vectors_active = 1;
}

void yukino_trace_fault_leave(void)
{
    if (!fault_vectors_active) return;
    __asm__ volatile("msr vbar_el1, %0\n\tisb" :: "r"(saved_vbar) : "memory");
    fault_vectors_active = 0;
}

void yukino_trace_stage(unsigned stage)
{
    if (!trace || trace[0] != LK_XNU_TRACE_MAGIC || trace[3] != 1 || !trace[1]) return;
    void (*callback)(lk_u64, lk_u64, lk_u64, lk_u64) = (void *)(lk_uptr)trace[1];
    callback(stage, 0, 0, 0);
}

void yukino_trace_begin(const void *args)
{
    trace = (volatile lk_u64 *)((const unsigned char *)args + LK_XNU_TRACE_OFFSET);
    if (trace[0] != LK_XNU_TRACE_MAGIC || trace[3] != 1) trace = 0;
    if (trace && trace[1] && trace[2]) {
        yukino_trace_fault_capsule[0] = trace[1];
        yukino_trace_fault_capsule[1] = trace[2];
    }
    yukino_trace_stage(4);
}

void yukino_trace_disable(void)
{
    yukino_trace_stage(0x19);
    yukino_trace_fault_leave();
    yukino_trace_fault_capsule[0] = 0;
    yukino_trace_fault_capsule[1] = 0;
    trace = 0; /* Before bootstrap TTBR0 is invalidated, never afterwards. */
}

void yukino_trace_putc(char ch)
{
    if (trace) yukino_trace_stage(0x100U | (unsigned char)ch);
}



void yukino_psci_probe_reset(void)
{
    unsigned long long frq, start, now;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frq));
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(start));
    if (!frq) frq = 24000000ull;
    do { __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now)); }
    while (now - start < frq * 6ull);
    register unsigned long long x0 __asm__("x0") = 0x84000009ull;
    register unsigned long long x1 __asm__("x1") = 0;
    int qemu_hvc = 0;
    (void)PE_parse_boot_argn("yukino-psci-hvc", &qemu_hvc, sizeof(qemu_hvc));
    if (qemu_hvc) __asm__ volatile("hvc #0" : : "r"(x0), "r"(x1) : "memory");
    else __asm__ volatile("smc #0" : : "r"(x0), "r"(x1) : "memory");
    for (;;) __asm__ volatile("wfi");
}
#if defined(__clang__)
#pragma clang attribute pop
#endif
