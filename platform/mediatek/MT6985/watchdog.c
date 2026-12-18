#include <platform/watchdog.h>
#include <lk/memory.h>

int mt6985_watchdog_resource(const struct lk_fdt *tree, struct lk_memory_range *range)
{
    if (!range) return -1;
    struct lk_memory_range candidate;
    lk_u32 count;
    int status = lk_fdt_root_resources(tree, "mediatek,mt6985-wdt", 0x1c007000,
                                       &candidate, 1, &count);
    if (status) return status;
    if (count != 1 || candidate.size != 0x100) return -1;
    *range = candidate;
    return 0;
}

int mt6985_watchdog_stop(volatile void *mapping, lk_u64 size,
                        lk_u32 *before, lk_u32 *after)
{
    if (!mapping || ((lk_uptr)mapping & 3) || size < 4 || !before || !after) return -1;
    volatile lk_u32 *mode = mapping;
    *before = *mode;
    if (*before == ~(lk_u32)0) return -1;
    /* Original corot LK +0x36704..0x3671c and the stock kernel stop path
     * independently use MODE_KEY=0x22000000 and clear only EN (bit 0).
     */
    if (*before & 1U) {
        *mode = (*before & ~1U) | 0x22000000U;
#if defined(__aarch64__)
        __asm__ volatile("dsb sy" ::: "memory");
#else
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
    }
    *after = *mode;
    return (*after & 1U) ? -1 : 0;
}
