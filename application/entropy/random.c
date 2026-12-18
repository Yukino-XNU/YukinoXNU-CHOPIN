#include <lk/entropy.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

int lk_entropy_fill(void *output, __SIZE_TYPE__ size)
{
    unsigned char *bytes = output;
    if (!output && size) return -1;
    for (__SIZE_TYPE__ offset = 0; offset < size;) {
        lk_u64 word = 0;
        int status = -1;
        for (unsigned retry = 0; retry < 128 && status == -1; ++retry)
            status = lk_entropy_word(&word);
        if (status) {
            for (__SIZE_TYPE__ i = 0; i < size; ++i)
                ((volatile unsigned char *)bytes)[i] = 0;
            return -1;
        }
        for (unsigned i = 0; i < 8 && offset < size; ++i, ++offset)
            bytes[offset] = (unsigned char)(word >> (8 * i));
    }
    return 0;
}

int lk_entropy_uniform(lk_u64 bound, lk_u64 *value)
{
    if (!value) return -1;
    *value = 0;
    if (!bound) return -1;
    /* Unsigned wrap computes 2^64 modulo bound without a 128-bit divide. */
    lk_u64 threshold = (0ULL - bound) % bound;
    for (unsigned retry = 0; retry < 128; ++retry) {
        lk_u64 word;
        if (lk_entropy_fill(&word, sizeof(word))) return -1;
        if (word >= threshold) { *value = word % bound; return 0; }
    }
    return -1;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
