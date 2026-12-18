#include <lk/cpu.h>

lk_u64 lk_cpu_ticks_to_us(lk_u64 ticks, lk_u32 frequency)
{
    if (!frequency) return 0;
    lk_u64 seconds = ticks / frequency;
    lk_u64 fraction = (ticks % frequency) * 1000000 / frequency;
    if (seconds > (~(lk_u64)0 - fraction) / 1000000) return ~(lk_u64)0;
    return seconds * 1000000 + fraction;
}
