#include <lk/entropy.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned calls, mode;
int lk_entropy_word(lk_u64 *value)
{
    ++calls;
    if (mode == 1) return -2;
    if (mode == 2 || (mode == 3 && calls > 2)) return -1;
    if (mode == 4 && calls < 4) return -1;
    *value = mode == 5 ? 0 : 0x0102030405060708ULL + calls;
    return 0;
}
int main(void)
{
    struct { unsigned char before[8], seed[64], after[8]; } buffer;
    for (mode = 0; mode < 6; ++mode) {
        memset(&buffer, 0xa5, sizeof(buffer)); calls = 0;
        int status = lk_entropy_seed(buffer.seed);
        for (unsigned i = 0; i < 8; ++i) assert(buffer.before[i] == 0xa5 && buffer.after[i] == 0xa5);
        if (mode == 0 || mode == 4) {
            assert(!status && calls == (mode == 0 ? 8U : 11U));
            assert(buffer.seed[0] == (mode == 0 ? 9 : 12) && buffer.seed[7] == 1);
        } else {
            assert(status);
            for (unsigned i = 0; i < 64; ++i) assert(!buffer.seed[i]);
            assert(calls == (mode == 1 ? 1U : mode == 2 ? 128U : mode == 3 ? 130U : 8U));
        }
        lk_entropy_clear(buffer.seed);
        for (unsigned i = 0; i < 64; ++i) assert(!buffer.seed[i]);
    }
    assert(lk_entropy_seed(NULL)); lk_entropy_clear(NULL);
    puts("Entropy: bounded retries, unsupported/refusal, zero-on-failure and canaries passed");
}
