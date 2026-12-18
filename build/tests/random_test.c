#include <lk/entropy.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned calls, mode;
static lk_u64 word;
int lk_entropy_word(lk_u64 *value)
{
    ++calls;
    if (mode == 1) return -2;
    if (mode == 2 || (mode == 3 && calls > 1)) return -1;
    if (mode == 4 && calls < 4) return -1;
    *value = mode == 5 && calls == 1 ? 0 : word;
    return 0;
}

int main(void)
{
    unsigned char buffer[33];
    for (unsigned length = 0; length <= 31; ++length) {
        memset(buffer, 0xa5, sizeof(buffer));
        mode = 0; calls = 0; word = 0x0102030405060708ULL;
        assert(!lk_entropy_fill(buffer + 1, length));
        assert(calls == (length + 7) / 8);
        assert(buffer[0] == 0xa5 && buffer[length + 1] == 0xa5);
        for (unsigned i = 0; i < length; ++i)
            assert(buffer[1 + i] == (unsigned char)(word >> ((i % 8) * 8)));
    }
    for (mode = 1; mode <= 4; ++mode) {
        memset(buffer, 0xa5, sizeof(buffer)); calls = 0;
        int status = lk_entropy_fill(buffer + 1, 23);
        assert(buffer[0] == 0xa5 && buffer[24] == 0xa5);
        assert(calls == (mode == 1 ? 1U : mode == 2 ? 128U : mode == 3 ? 129U : 6U));
        assert((status == 0) == (mode == 4));
        if (status) for (unsigned i = 1; i <= 23; ++i) assert(buffer[i] == 0);
    }
    assert(!lk_entropy_fill(NULL, 0)); assert(lk_entropy_fill(NULL, 1));
    lk_u64 result = 42;
    assert(lk_entropy_uniform(0, &result) && result == 0);
    assert(lk_entropy_uniform(1, NULL));
    mode = 0; calls = 0; word = 0;
    assert(!lk_entropy_uniform(1, &result) && result == 0);
    calls = 0;
    assert(lk_entropy_uniform(10, &result) && calls == 128 && result == 0);
    mode = 5; calls = 0; word = 19;
    assert(!lk_entropy_uniform(10, &result) && result == 9 && calls == 2);
    mode = 0; word = ~0ULL - 1;
    assert(!lk_entropy_uniform(~0ULL, &result) && result == word);
    mode = 1; result = 42;
    assert(lk_entropy_uniform(10, &result) && result == 0);
    puts("Hardware random: byte tails, bounded retries, failure wiping and unbiased rejection passed");
}
