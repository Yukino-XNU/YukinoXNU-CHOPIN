#pragma once

#include <lk/fdt.h>
#include <lk/memory_map.h>

/* Direct root resource, exact MT6985 compatible and known TOPRGU address. */
int mt6985_watchdog_resource(const struct lk_fdt *tree, struct lk_memory_range *range);
/* Diagnostic only: clear AP watchdog EN, preserving other mode settings.
 * Caller supplies a verified, aligned MMIO mapping; length/status/reset registers
 * are never written. Returns -1 if readback still reports an enabled watchdog.
 */
int mt6985_watchdog_stop(volatile void *mapping, lk_u64 size,
                        lk_u32 *before, lk_u32 *after);
