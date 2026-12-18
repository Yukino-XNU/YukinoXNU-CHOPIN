#include <lk/memu.h>

void lk_key_edges_init(struct lk_key_edges *state, lk_u64 debounce)
{
    *state = (struct lk_key_edges){.debounce = debounce, .stable = ~0U};
}

enum lk_memu_key lk_key_edges_update(struct lk_key_edges *s, lk_u32 pressed, lk_u64 now)
{
    if (!s || !s->debounce) return LK_MEMU_NONE;
    if (pressed & ~7U) { s->initialized = s->armed = 0; s->stable = ~0U; return LK_MEMU_NONE; }
    if (!s->initialized || s->candidate != pressed) {
        s->initialized = 1; s->candidate = pressed; s->changed = now;
        return LK_MEMU_NONE;
    }
    if (now - s->changed < s->debounce || s->stable == pressed) return LK_MEMU_NONE;
    s->stable = pressed;
    if (!pressed) { s->armed = 1; return LK_MEMU_NONE; }
    if (!s->armed) return LK_MEMU_NONE;
    s->armed = 0; /* Chords and held keys require a full release to rearm. */
    return pressed == LK_KEY_UP ? LK_MEMU_UP : pressed == LK_KEY_DOWN ? LK_MEMU_DOWN :
           pressed == LK_KEY_POWER ? LK_MEMU_CONFIRM : LK_MEMU_NONE;
}
