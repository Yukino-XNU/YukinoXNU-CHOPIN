#pragma once

/* Ordinary RAM only, including compiler-generated structure copies. Never
 * MMIO: access width is selected for alignment. memcpy requires no overlap.
 */
void *memcpy(void *destination, const void *source, __SIZE_TYPE__ size);
void *memset(void *destination, int value, __SIZE_TYPE__ size);
