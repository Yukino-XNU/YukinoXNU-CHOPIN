#include <lk/memu.h>
#include <lk/log.h>
#include <lk/simplefb.h>
#include <lk/simplefb_draw.h>

/* Platform idle hook: weak by default, overridden by the chopin diagnostic
 * build.  It is called from both menu poll loops so the bounded watchdog
 * service gets real periodic time, including the input-unavailable loop. */
__attribute__((weak)) void lk_platform_idle_tick(void) { }

void lk_memu_render(const struct lk_memu *menu)
{
    if (!menu || !menu->entries || !menu->count || menu->count > LK_MEMU_MAX_ENTRIES ||
        menu->selected >= menu->count) return;
    lk_puts("\nYukinoXNU boot menu\n");
    for (lk_u32 i = 0; i < menu->count; ++i) {
        lk_puts(i == menu->selected ? " > " : "   ");
        lk_puts(menu->entries[i].name);
        lk_puts(menu->entries[i].unavailable ? " [unavailable]\n" : " [ready]\n");
    }
    const char *reason = menu->entries[menu->selected].unavailable;
    if (reason) { lk_puts("   "); lk_puts(reason); lk_puts("\n"); }
    lk_puts("Volume +/-: select | Power: boot\n");
}

static void draw_menu(struct lk_memu *menu)
{
    if (menu->render) menu->render(menu, menu->render_context);
    else lk_memu_render(menu);
}

_Noreturn void lk_memu_run(struct lk_memu *menu)
{
    int input = lk_device_memu_input_init();
    draw_menu(menu);
    if (input) {
        lk_puts("YukinoXNU: menu input unavailable on this device\n");
#ifdef LK_CHOPIN_ENTRY_DIAGNOSTIC
        for (;;) { lk_platform_idle_tick(); __asm__ volatile("yield" ::: "memory"); }
#else
        for (;;) __asm__ volatile("wfe");
#endif
    }
    for (;;) {
        enum lk_memu_key key = lk_device_memu_poll();
        enum lk_memu_action action = lk_memu_step(menu, key);
        if (action == LK_MEMU_REDRAW) {
            menu->notice = 0;
            draw_menu(menu);
        }
        if (action == LK_MEMU_BLOCKED) {
            const char *reason = menu->entries[menu->selected].unavailable;
            menu->notice = reason ? reason : "handoff missing";
            if (menu->render) {
                draw_menu(menu);
            } else {
                lk_puts("YukinoXNU: cannot boot: ");
                lk_puts(menu->notice); lk_puts("\n");
            }
        }
        if (action == LK_MEMU_BOOT) {
            const struct lk_memu_entry *entry = &menu->entries[menu->selected];
            /* Hand the panel from the menu to the boot log. Clear the menu
             * once and reset the text cursor, so boot output starts at the
             * top instead of over the selection page. */
            if (menu->render && menu->render_context) {
                struct lk_fb_console *fb = menu->render_context;
                if (fb && fb->pixels) {
                    lk_fb_fill_rect(fb, 0, 0, (int)fb->framebuffer.width,
                                    (int)fb->framebuffer.height, 0x000000U);
                    lk_simplefb_discard_pending(fb);
                    fb->column = fb->row = 0;
                }
            }
            entry->boot(entry->context);
            /* A returning kernel/handoff is a failure, never an automatic retry. */
            lk_puts("YukinoXNU: kernel handoff unexpectedly returned\n");
            for (;;) __asm__ volatile("wfe");
        }
        /* Optional: publish a coalesced console scroll that is still pending.
         * It only submits when the console's batch window has expired. */
#ifdef LK_CHOPIN_ENTRY_DIAGNOSTIC
        lk_platform_idle_tick();
#endif
        if (menu->idle) menu->idle(menu->idle_context);
        /* DAIF is masked: WFE could sleep forever with polled keys/UART.
         * No output or allocation while idle. */
        __asm__ volatile("yield" ::: "memory");
    }
}
