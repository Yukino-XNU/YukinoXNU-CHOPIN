#pragma once

#include <lk/types.h>

int lk_cpu_dsu110_decode(lk_u64 config, lk_u32 *cores, lk_u32 *pes);
const char *lk_cpu_arm_part(lk_u32 part);
/* Report the executing ARM64 CPU only; does not start other cores. */
void lk_cpu_log_info(const char *role);
/* Local I-cache only. MMU, D-cache and firmware frequency controls untouched. */
lk_u64 lk_cpu_enable_icache(lk_u64 exception_level);
/* arm64 boot protocol requires EL1 access to the physical counter. */
lk_u64 lk_cpu_ticks(void) __attribute__((visibility("hidden")));
lk_u32 lk_cpu_counter_frequency(void);
lk_u64 lk_cpu_ticks_to_us(lk_u64 ticks, lk_u32 frequency);
