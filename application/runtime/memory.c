#include <lk/memory.h>

typedef __UINT64_TYPE__ word __attribute__((may_alias));

void *memcpy(void *destination, const void *source, __SIZE_TYPE__ size)
{
    volatile unsigned char *d = destination;
    const volatile unsigned char *s = source;
    if (!(((__UINTPTR_TYPE__)d ^ (__UINTPTR_TYPE__)s) & 7)) {
        while (size && ((__UINTPTR_TYPE__)d & 7)) { *d++ = *s++; --size; }
        while (size >= 8) {
            *(volatile word *)d = *(const volatile word *)s;
            d += 8; s += 8; size -= 8;
        }
    }
    while (size--) *d++ = *s++;
    return destination;
}

void *memset(void *destination, int value, __SIZE_TYPE__ size)
{
    volatile unsigned char *d = destination;
    unsigned char byte = (unsigned char)value;
    while (size && ((__UINTPTR_TYPE__)d & 7)) { *d++ = byte; --size; }
    word fill = (word)byte * 0x0101010101010101ULL;
    while (size >= 8) {
        *(volatile word *)d = fill;
        d += 8; size -= 8;
    }
    while (size--) *d++ = byte;
    return destination;
}
