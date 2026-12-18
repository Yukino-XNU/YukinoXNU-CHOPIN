#pragma once

#include <lk/memory_map.h>
#include <lk/fdt.h>

/* Never touch an MMIO address until a platform implementation verifies it. */
void lk_platform_puts(const char *text);
/* Additional firmware-owned regions derived from the current boot's FDT. */
int lk_platform_reserved(const struct lk_fdt *tree, struct lk_memory_range *ranges,
                          lk_u32 capacity, lk_u32 *count);
#ifdef LK_DIAGNOSTIC_WATCHDOG
/* Explicit diagnostic policy, separate from ordinary loader initialization. */
void lk_platform_watchdog_diagnostic(const struct lk_fdt *tree);
#endif

#ifdef LK_CHOPIN_MINIMAL
void lk_platform_pmsg_replay(lk_u64 fdt_address, int fdt_ok, int memory_ok, int console_ok, int pmsg_ok);
_Noreturn void lk_platform_minimal_finish(void);
#endif
