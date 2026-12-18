#include <assert.h>
#include <stdio.h>
#include <string.h>

void *lk_test_memcpy(void *, const void *, __SIZE_TYPE__);
void *lk_test_memset(void *, int, __SIZE_TYPE__);

int main(void)
{
    unsigned char source[160], actual[160], expected[160];
    for (unsigned int i = 0; i < sizeof(source); ++i) source[i] = i * 37U;
    for (unsigned int offset = 0; offset < 8; ++offset) {
        for (unsigned int size = 0; size <= 96; ++size) {
            for (unsigned int from = 0; from < 8; ++from) {
                memset(actual, 0xa5, sizeof(actual));
                memcpy(expected, actual, sizeof(actual));
                memcpy(expected + 16 + offset, source + from, size);
                assert(lk_test_memcpy(actual + 16 + offset, source + from, size) == actual + 16 + offset);
                assert(!memcmp(actual, expected, sizeof(actual)));
            }
            const int values[] = {0, 0x123, -1};
            for (unsigned int i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
                memset(actual, 0xa5, sizeof(actual));
                memcpy(expected, actual, sizeof(actual));
                memset(expected + 16 + offset, values[i], size);
                assert(lk_test_memset(actual + 16 + offset, values[i], size) == actual + 16 + offset);
                assert(!memcmp(actual, expected, sizeof(actual)));
            }
        }
    }
    assert(!lk_test_memcpy(NULL, NULL, 0));
    assert(!lk_test_memset(NULL, 0, 0));
    puts("Runtime RAM: aligned/unaligned copies, fill, bounds and zero length passed");
}
