#include <lk/memu.h>

int lk_memu_open(struct lk_memu *menu, const struct lk_memu_entry *entries, lk_u32 count)
{
    if (!menu || !entries || !count || count > LK_MEMU_MAX_ENTRIES) return -1;
    for (lk_u32 i = 0; i < count; ++i)
        if (!entries[i].name || !*entries[i].name ||
            (!entries[i].unavailable && !entries[i].boot)) return -1;
    *menu = (struct lk_memu){.entries = entries, .count = count};
    return 0;
}

enum lk_memu_action lk_memu_step(struct lk_memu *menu, enum lk_memu_key key)
{
    if (!menu || !menu->entries || !menu->count || menu->count > LK_MEMU_MAX_ENTRIES ||
        menu->selected >= menu->count || menu->committed) return LK_MEMU_IDLE;
    if (key == LK_MEMU_UP || key == LK_MEMU_DOWN) {
        if (menu->count == 1) return LK_MEMU_IDLE;
        menu->selected = key == LK_MEMU_UP ? (menu->selected + menu->count - 1) % menu->count :
                                            (menu->selected + 1) % menu->count;
        return LK_MEMU_REDRAW;
    }
    if (key != LK_MEMU_CONFIRM) return LK_MEMU_IDLE;
    const struct lk_memu_entry *entry = &menu->entries[menu->selected];
    if (entry->unavailable || !entry->boot) return LK_MEMU_BLOCKED;
    menu->committed = 1;
    return LK_MEMU_BOOT;
}
