#include <lk/memu.h>
#include <assert.h>
#include <stdio.h>

static void settle(struct lk_key_edges *s, lk_u32 keys, lk_u64 now, enum lk_memu_key expected)
{
    assert(lk_key_edges_update(s, keys, now) == LK_MEMU_NONE);
    assert(lk_key_edges_update(s, keys, now + 29) == LK_MEMU_NONE);
    assert(lk_key_edges_update(s, keys, now + 30) == expected);
    assert(lk_key_edges_update(s, keys, now + 3000) == LK_MEMU_NONE);
}
int main(void)
{
    struct lk_key_edges s;
    lk_key_edges_init(&s, 30);
    settle(&s, LK_KEY_POWER, 0, LK_MEMU_NONE); /* Held during boot. */
    settle(&s, 0, 4000, LK_MEMU_NONE);
    settle(&s, LK_KEY_POWER, 8000, LK_MEMU_CONFIRM);
    settle(&s, LK_KEY_UP, 12000, LK_MEMU_NONE); /* No full release yet. */
    settle(&s, 0, 16000, LK_MEMU_NONE);
    settle(&s, LK_KEY_UP, 20000, LK_MEMU_UP);
    settle(&s, 0, 24000, LK_MEMU_NONE);
    assert(lk_key_edges_update(&s, LK_KEY_DOWN, 28000) == LK_MEMU_NONE);
    assert(lk_key_edges_update(&s, 0, 28010) == LK_MEMU_NONE);
    assert(lk_key_edges_update(&s, LK_KEY_DOWN, 28020) == LK_MEMU_NONE);
    assert(lk_key_edges_update(&s, LK_KEY_DOWN, 28049) == LK_MEMU_NONE);
    assert(lk_key_edges_update(&s, LK_KEY_DOWN, 28050) == LK_MEMU_DOWN);
    settle(&s, 0, 32000, LK_MEMU_NONE);
    settle(&s, LK_KEY_POWER | LK_KEY_UP, 36000, LK_MEMU_NONE);
    settle(&s, LK_KEY_POWER, 40000, LK_MEMU_NONE); /* Chord must not confirm. */
    settle(&s, 0, 44000, LK_MEMU_NONE);
    assert(lk_key_edges_update(&s, ~0U, 48000) == LK_MEMU_NONE);
    settle(&s, LK_KEY_POWER, 48001, LK_MEMU_NONE); /* Failed read must disarm. */
    settle(&s, 0, 52000, LK_MEMU_NONE);
    settle(&s, LK_KEY_POWER, 56000, LK_MEMU_CONFIRM);
    lk_key_edges_init(&s, 30);
    settle(&s, 0, ~0ULL - 10, LK_MEMU_NONE); /* Counter wrap. */
    settle(&s, LK_KEY_DOWN, 4000, LK_MEMU_DOWN);
    puts("Keys: debounce, held-at-boot, chords, single press, fault rearm and counter wrap passed");
}
