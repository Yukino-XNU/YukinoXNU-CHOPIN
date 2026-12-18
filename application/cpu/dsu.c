#include <lk/cpu.h>

/* Arm DSU-110 TRM 101381_0400_11, A.1.1: NUMCORE[3:0], NUMPE[8:4],
 * both encode the count minus one. DSU-110 supports up to twelve cores.
 */
int lk_cpu_dsu110_decode(lk_u64 config, lk_u32 *cores, lk_u32 *pes)
{
    if (!cores || !pes) return -1;
    *cores = *pes = 0;
    if (!config || config == ~(lk_u64)0) return -1;
    lk_u32 c = (config & 15) + 1, p = ((config >> 4) & 31) + 1;
    if (c > 12 || p < c || p > 24) return -1;
    *cores = c; *pes = p;
    return 0;
}
