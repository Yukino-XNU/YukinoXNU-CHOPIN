#pragma once
#include <lk/fdt.h>
/* M20d: run the single-write permission experiment after all read-only checks.
 * This function never returns; it ends in a one-shot terminal or exception. */
int lk_platform_wdt_oneshot_run(const struct lk_fdt *tree);
