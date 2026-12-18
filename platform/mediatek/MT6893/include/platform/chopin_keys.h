#pragma once
#include <lk/fdt.h>
#include <lk/types.h>

#define CHOPIN_KP_BASE 0x10010000ull
#define CHOPIN_KP_SIZE 0x1000u
#define CHOPIN_KP_MEM1 0x04u
#define CHOPIN_KP_MEM2 0x08u
#define CHOPIN_KP_MEM3 0x0Cu
#define CHOPIN_KP_MEM4 0x10u
#define CHOPIN_KP_MEM5 0x14u

struct chopin_keypad {
    volatile unsigned short *base;
    lk_u64 base_address;
};

/* Read-only keypad backend: 16-bit active-low KP_MEM1..5, volume keys on
 * hardware scan index 0/1 (FDT kpd-hw-init-map 0x73/0x72). No writes. */
int chopin_keypad_init(struct chopin_keypad *k, const struct lk_fdt *tree);
int chopin_keypad_sample(const struct chopin_keypad *k, lk_u32 *pressed,
                         lk_u32 *raw_mem1);
