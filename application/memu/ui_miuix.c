/* Full-screen dark boot menu based on the YukinoXNU UEFI draft.
 * The menu owns the framebuffer: keys only redraw selection, no text log is
 * emitted.  memu/console.c clears and resets the text console only after the
 * user confirms an available target. */
#include <lk/cpu.h>
#include <lk/memu.h>
#include <lk/miuix_assets.h>
#include <lk/simplefb_draw.h>

#define C_PAGE 0x000000U
#define C_CARD 0x242424U
#define C_SELECTED 0x4788FFU
#define C_TEXT 0xE6E6E6U
#define C_MUTED 0x737373U
#define C_DIVIDER 0x393939U
#define C_KEY 0x434343U
#define C_KEY_INNER 0x3A3A3AU
#define C_NOTICE 0xFF453AU
#define C_NOTICE_BG 0x2E0603U
#define C_ANDROID_BG 0x143D2AU
#define C_ANDROID 0x3DDC84U
#define C_IOS_BG 0x2A2A2AU
#define C_IOS 0xF2F2F2U

/* Per-device overrides; generic builds fall back to the values the LK build
 * already exports for the hardware spec grid. */
#ifndef LK_MIUIX_CPU
#ifdef LK_SOC_NAME
#define LK_MIUIX_CPU LK_SOC_NAME
#else
#define LK_MIUIX_CPU "CPU"
#endif
#endif
#ifndef LK_MIUIX_MODEL
#ifdef LK_DEVICE_CODENAME
#define LK_MIUIX_MODEL LK_DEVICE_CODENAME
#else
#define LK_MIUIX_MODEL "device"
#endif
#endif

static int name_is(const char *name, const char *want)
{
    if (!name || !want) return 0;
    while (*name && *want && *name == *want) { ++name; ++want; }
    return !*name && !*want;
}

static void draw_mask(struct lk_fb_console *fb, int x, int y,
                      const unsigned char *alpha, unsigned w, unsigned h,
                      lk_u32 fg, lk_u32 bg)
{
    lk_fb_draw_mask(fb, x, y, (int)w, (int)h, alpha, w, h, fg, bg);
}

static void draw_item(struct lk_fb_console *fb, int x, int y, int w, int h,
                      int selected, const char *name, const char *pending)
{
    int radius = h / 2;
    int android = name_is(name, "Android");
    int ios = name_is(name, "iOS");
    lk_u32 outline = selected ? C_SELECTED : C_CARD;
    lk_fb_fill_round_rect(fb, x, y, w, h, radius, outline, C_PAGE);
    lk_fb_fill_round_rect(fb, x + 3, y + 3, w - 6, h - 6, radius - 3,
                          C_CARD, outline);
    int icon_size = h * 55 / 100;
    int ix = x + 24, iy = y + (h - icon_size) / 2;
    lk_u32 icon_bg = android ? C_ANDROID_BG : C_IOS_BG;
    lk_u32 icon_fg = android ? C_ANDROID : C_IOS;
    lk_fb_fill_round_rect(fb, ix, iy, icon_size, icon_size, icon_size / 4,
                          icon_bg, C_CARD);
    const unsigned char *icon = android ? lk_miuix_android_icon :
        lk_miuix_ios_icon;
    unsigned iw = android ? LK_MIUIX_ANDROID_ICON_W : LK_MIUIX_IOS_ICON_W;
    unsigned ih = android ? LK_MIUIX_ANDROID_ICON_H : LK_MIUIX_IOS_ICON_H;
    int draw_icon = icon_size * 64 / 100;
    lk_fb_draw_mask(fb, ix + (icon_size - draw_icon) / 2,
                    iy + (icon_size - draw_icon) / 2, draw_icon, draw_icon,
                    icon, iw, ih, icon_fg, icon_bg);

    int tx = ix + icon_size + 40;
    int note_h = pending ? lk_fb_text_height(1) : 0;
    int block, ly;
    if (android || ios) {
        const unsigned char *label = android ? lk_miuix_android_label :
            lk_miuix_ios_label;
        unsigned lw = android ? LK_MIUIX_ANDROID_LABEL_W :
            LK_MIUIX_IOS_LABEL_W;
        unsigned lh = android ? LK_MIUIX_ANDROID_LABEL_H :
            LK_MIUIX_IOS_LABEL_H;
        block = (int)lh + (pending ? note_h + 6 : 0);
        ly = y + (h - block) / 2;
        draw_mask(fb, tx, ly, label, lw, lh, C_TEXT, C_CARD);
        if (pending)
            lk_fb_draw_text(fb, tx, ly + (int)lh + 6, pending,
                            C_MUTED, C_CARD, 1);
    } else {
        /* Unknown entries use the built-in font so this renderer is not tied
         * to the Android/iOS pair. */
        int lh = lk_fb_text_height(2);
        block = lh + (pending ? note_h + 6 : 0);
        ly = y + (h - block) / 2;
        lk_fb_draw_text(fb, tx, ly, name ? name : "", C_TEXT, C_CARD, 2);
        if (pending)
            lk_fb_draw_text(fb, tx, ly + lh + 6, pending,
                            C_MUTED, C_CARD, 1);
    }
}

/* The select/confirm hint bar fades out of the way after a few seconds and
 * comes back on the next key press. The menu idle loop calls the hook below;
 * it only repaints the small hint rectangle, never the whole page. */
#define HINT_TIMEOUT_SECONDS 4U
#define HINT_PILL_H 76
#define HINT_PILL_W 145
#define HINT_GAP 24
#define HINT_TOTAL_W (HINT_PILL_W * 2 + HINT_GAP)

static int hints_visible = 1;
static lk_u64 hints_deadline;

static lk_u64 ui_ticks(struct lk_fb_console *fb)
{
    return fb->ticks ? fb->ticks() : 0;
}

static lk_u64 hint_timeout(void)
{
    lk_u32 hz = lk_cpu_counter_frequency();
    if (hz < 1000 || hz > 1000000000U) return 0;
    return (lk_u64)hz * HINT_TIMEOUT_SECONDS;
}

static void draw_key_hints(struct lk_fb_console *fb, int W, int H)
{
    int pill_y = H - 110;
    int px = (W - HINT_TOTAL_W) / 2;
    for (int i = 0; i < 2; ++i) {
        const unsigned char *label = i ? lk_miuix_confirm : lk_miuix_select;
        unsigned lw = i ? LK_MIUIX_CONFIRM_W : LK_MIUIX_SELECT_W;
        unsigned lh = i ? LK_MIUIX_CONFIRM_H : LK_MIUIX_SELECT_H;
        const unsigned char *key = i ? lk_miuix_key_confirm :
            lk_miuix_key_select;
        unsigned kw = i ? LK_MIUIX_KEY_CONFIRM_W : LK_MIUIX_KEY_SELECT_W;
        unsigned kh = i ? LK_MIUIX_KEY_CONFIRM_H : LK_MIUIX_KEY_SELECT_H;
        lk_fb_fill_round_rect(fb, px, pill_y, HINT_PILL_W, HINT_PILL_H,
                              HINT_PILL_H / 2, C_KEY, C_PAGE);
        lk_fb_fill_round_rect(fb, px + 20, pill_y + 18, 40, 40, 10,
                              C_KEY_INNER, C_KEY);
        lk_fb_draw_mask(fb, px + 24, pill_y + 22, 32, 32, key, kw, kh,
                        C_TEXT, C_KEY_INNER);
        draw_mask(fb, px + 70, pill_y + (HINT_PILL_H - (int)lh) / 2, label,
                  lw, lh, C_TEXT, C_KEY);
        px += HINT_PILL_W + HINT_GAP;
    }
}

static void erase_key_hints(struct lk_fb_console *fb, int W, int H)
{
    int pill_y = H - 110;
    lk_fb_fill_rect(fb, (W - HINT_TOTAL_W) / 2 - 4, pill_y - 4,
                    HINT_TOTAL_W + 8, HINT_PILL_H + 8, C_PAGE);
}

static void arm_key_hints(struct lk_fb_console *fb)
{
    lk_u64 timeout = hint_timeout();
    hints_deadline = timeout ? ui_ticks(fb) + timeout : 0;
    hints_visible = 1;
}

void lk_memu_idle_miuix(void *context)
{
    struct lk_fb_console *fb = context;
    if (!fb || !fb->pixels || !hints_visible || !hints_deadline) return;
    if (ui_ticks(fb) < hints_deadline) return;
    hints_visible = 0;
    hints_deadline = 0;
    erase_key_hints(fb, (int)fb->framebuffer.width,
                    (int)fb->framebuffer.height);
    lk_simplefb_discard_pending(fb);
    fb->column = fb->row = 0;
}

void lk_memu_render_miuix(const struct lk_memu *menu, void *context)
{
    struct lk_fb_console *fb = context;
    if (!menu || !fb || !fb->pixels) {
        if (menu) lk_memu_render(menu);
        return;
    }
    int W = (int)fb->framebuffer.width;
    int H = (int)fb->framebuffer.height;
    int margin = W / 14;
    if (margin < 32) margin = 32;
    int divider_y = H * 82 / 100;

    /* The static page is painted once. Selecting another entry only repaints
     * the two opaque cards and the notice band, so volume keys never flash a
     * full black frame through the direct-scanout panel. A stray console line
     * (dirty/pending) forces the full repaint so nothing can be left behind. */
    static const void *painted_pixels;
    static int painted_width, painted_height;
    int first = painted_pixels != (const void *)fb->pixels ||
                painted_width != W || painted_height != H ||
                fb->dirty || fb->pending_scroll || fb->preview_clear ||
                fb->clear_from;
    if (first) {
        lk_fb_fill_rect(fb, 0, 0, W, H, C_PAGE);
        painted_pixels = (const void *)fb->pixels;
        painted_width = W;
        painted_height = H;

        /* Avatar + brand block, horizontally centred as one group. */
        int avatar = W / 4;
        int gap = W / 32;
        int title_h = LK_MIUIX_TITLE_H;
        int title_w = LK_MIUIX_TITLE_W;
        int sub_w = LK_MIUIX_SUBTITLE_W;
        int sub_h = LK_MIUIX_SUBTITLE_H;
        int text_w = title_w > sub_w ? title_w : sub_w;
        int group_w = avatar + gap + text_w;
        int gx = (W - group_w) / 2;
        int ay = H / 14;
        int cy = ay + avatar / 2;
        lk_fb_draw_gray_circle(fb, gx + avatar / 2, cy, avatar,
                               lk_miuix_avatar, LK_MIUIX_AVATAR_SIZE, 0x5A5A5AU);
        int ty = ay + (avatar - (title_h + 10 + sub_h)) / 2;
        int bx = gx + avatar + gap;
        draw_mask(fb, bx, ty, lk_miuix_title, LK_MIUIX_TITLE_W,
                  LK_MIUIX_TITLE_H, C_TEXT, C_PAGE);
        draw_mask(fb, bx + (title_w - sub_w) / 2, ty + title_h + 10,
                  lk_miuix_subtitle, LK_MIUIX_SUBTITLE_W, LK_MIUIX_SUBTITLE_H,
                  C_MUTED, C_PAGE);

        /* Divider + hardware spec grid. */
        lk_fb_fill_rect(fb, margin, divider_y, W - 2 * margin, 2, C_DIVIDER);
        int spec_y = divider_y + 28;
        int half = (W - 2 * margin) / 2;
        draw_mask(fb, margin, spec_y, lk_miuix_cpu_label,
                  LK_MIUIX_CPU_LABEL_W, LK_MIUIX_CPU_LABEL_H, C_MUTED, C_PAGE);
        lk_fb_draw_text(fb, margin, spec_y + 32, LK_MIUIX_CPU,
                        C_TEXT, C_PAGE, 1);
        draw_mask(fb, margin + half + 20, spec_y, lk_miuix_model_label,
                  LK_MIUIX_MODEL_LABEL_W, LK_MIUIX_MODEL_LABEL_H,
                  C_MUTED, C_PAGE);
        lk_fb_draw_text(fb, margin + half + 20, spec_y + 32, LK_MIUIX_MODEL,
                        C_TEXT, C_PAGE, 1);

        draw_key_hints(fb, W, H);
    }

    /* Two large pills, Android first to match the draft. Both are opaque and
     * are always repainted: the old blue ring is fully covered by the card
     * body, and the new ring appears in the same pass. */
    int item_w = W * 58 / 100;
    int item_h = W * 15 / 100;
    if (item_h < 140) item_h = 140;
    int item_x = (W - item_w) / 2;
    int item_gap = W / 40;
    int iy = H * 46 / 100;
    for (int i = 0; i < (int)menu->count && i < 2; ++i) {
        draw_item(fb, item_x, iy, item_w, item_h,
                  i == (int)menu->selected, menu->entries[i].name,
                  menu->entries[i].unavailable);
        iy += item_h + item_gap;
    }

    /* Bring the hint bar back on any key-driven render, then restart its
     * idle timer. It is erased by lk_memu_idle_miuix after a quiet period. */
    if (!hints_visible) draw_key_hints(fb, W, H);
    arm_key_hints(fb);

    /* Clear the whole notice band, not just this notice's width, so a wider
     * previous message cannot leave a tail behind. The band is empty space
     * between the cards and the divider. */
    lk_fb_fill_rect(fb, margin, divider_y - 70, W - 2 * margin, 52, C_PAGE);
    if (menu->notice) {
        int nw = lk_fb_text_width(menu->notice, 1) + 32;
        lk_fb_fill_round_rect(fb, margin, divider_y - 68, nw, 48, 24,
                              C_NOTICE_BG, C_PAGE);
        lk_fb_draw_text(fb, margin + 16, divider_y - 58, menu->notice,
                        C_NOTICE, C_NOTICE_BG, 1);
    }

    /* Any text the console queued before the page was painted (key events,
     * deferred scroll lines, a background clear) must not land on top of the
     * selection page later. The UI owns the whole framebuffer while it runs. */
    lk_simplefb_discard_pending(fb);
    fb->column = fb->row = 0;
}
