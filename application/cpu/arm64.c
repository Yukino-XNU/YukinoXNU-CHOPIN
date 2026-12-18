#include <lk/cpu.h>
#include <lk/log.h>

const char *lk_cpu_arm_part(lk_u32 part)
{
    switch (part) {
    case 0xd03: return "Cortex-A53";
    case 0xd07: return "Cortex-A57";
    case 0xd46: return "Cortex-A510";
    case 0xd4d: return "Cortex-A715";
    case 0xd4e: return "Cortex-X3";
    default: return "unidentified ARM part";
    }
}

void lk_cpu_log_info(const char *role)
{
    lk_u64 midr, mpidr;
    __asm__ volatile("mrs %0, midr_el1" : "=r"(midr));
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    lk_u32 implementer = (midr >> 24) & 255, part = (midr >> 4) & 4095;
    lk_puts("YukinoXNU: "); lk_puts(role); lk_puts(" CPU ");
    lk_puts(implementer == 0x41 ? lk_cpu_arm_part(part) : "unidentified implementer");
    lk_puts(" affinity="); lk_puthex(mpidr & 0xff00ffffffULL);
    lk_puts("\n");
    lk_debug_event("cpu.midr", midr);
    lk_debug_event("cpu.mpidr", mpidr);
#ifdef LK_DEBUG
    lk_u64 revidr;
    __asm__ volatile("mrs %0, revidr_el1" : "=r"(revidr));
    lk_debug_event("cpu.revidr", revidr);
#endif
}

/* The entry has already checked M=C=0 and installed exception vectors.
 * The loaded image is immutable and clean to PoC under the boot protocol.
 */
lk_u64 lk_cpu_enable_icache(lk_u64 exception_level)
{
    lk_u64 control;
    if (exception_level == 2) __asm__ volatile("mrs %0, sctlr_el2" : "=r"(control));
    else __asm__ volatile("mrs %0, sctlr_el1" : "=r"(control));
    if (!(control & (1U << 12))) {
        __asm__ volatile("dsb sy; ic iallu; dsb sy; isb" ::: "memory");
        control |= 1U << 12;
        if (exception_level == 2)
            __asm__ volatile("msr sctlr_el2, %0; isb" :: "r"(control) : "memory");
        else __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(control) : "memory");
    }
    if (exception_level == 2) __asm__ volatile("mrs %0, sctlr_el2" : "=r"(control));
    else __asm__ volatile("mrs %0, sctlr_el1" : "=r"(control));
    return control;
}

lk_u64 lk_cpu_ticks(void)
{
    lk_u64 ticks;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(ticks) :: "memory");
    return ticks;
}

lk_u32 lk_cpu_counter_frequency(void)
{
    lk_u64 frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    return (lk_u32)frequency;
}
