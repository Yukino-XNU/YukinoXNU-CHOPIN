#pragma once

#include <lk/fdt.h>
#include <lk/font.h>

enum lk_pixel_format {
    LK_PIXEL_XRGB8888 = 1, LK_PIXEL_ARGB8888,
    LK_PIXEL_XBGR8888, LK_PIXEL_ABGR8888, LK_PIXEL_RGB565,
    LK_PIXEL_RGBA8888, LK_PIXEL_BGRA8888,
};

struct lk_framebuffer {
    lk_u64 base, size;
    lk_u32 width, height, stride;
    enum lk_pixel_format format;
};

struct lk_fb_stats {
    lk_u64 render_ticks, clear_ticks, scroll_ticks, present_ticks, present_calls;
};

/* Deferred-scroll line buffer. It must cover the widest console that wants
 * coalesced scrolling: 1080p at the built-in font is 72 columns, 2160p is 144.
 */
#define LK_FB_SCROLL_COLUMNS 160U
/* Keep each visible shift small enough to read as a scroll instead of a page
 * flip. 60Hz partial batches still publish at most every 16.7ms. */
#define LK_FB_SCROLL_BATCH_MAX 4U

/* Optional exclusive workspace. Lazy native glyphs, already packed in this
 * console's pixel format. Each row is aligned for paired pixel transfers.
 */
struct lk_fb_glyph_cache {
    lk_u64 words[95][LK_FONT_HEIGHT][(LK_FONT_WIDTH + 1) / 2];
    unsigned char ready[95];
};

struct lk_fb_console {
    struct lk_framebuffer framebuffer;
    volatile unsigned char *pixels;
    lk_u32 column, row, columns, rows, scale;
    void (*present)(void *context);
    void *present_context;
    int dirty;
    lk_u32 clear_from;
    lk_u32 palette[256];
    lk_u64 (*ticks)(void);
    struct lk_fb_stats stats;
    struct lk_fb_glyph_cache *glyph_cache;
    /* Coalesced scrolling: completed lines are held in `pending` and the
     * panel is shifted once per interval or every `scroll_batch` lines.
     * scroll_interval==0 keeps the immediate per-line scroll path.
     */
    lk_u64 scroll_interval, pending_since, last_line;
    lk_u32 scroll_batch, pending_scroll, preview_clear, line_length;
    char line[LK_FB_SCROLL_COLUMNS + 1];
    char pending[LK_FB_SCROLL_BATCH_MAX][LK_FB_SCROLL_COLUMNS + 1];
    unsigned char pending_length[LK_FB_SCROLL_BATCH_MAX];
};

/* Metadata only. Supports one enabled /chosen/framebuffer@... with direct reg.
 * No clock, regulator, display-controller or panel initialization is performed.
 * Returns -2 when absent, -3 for unsupported metadata, -1 for invalid metadata.
 */
int lk_simplefb_from_fdt(const struct lk_fdt *tree, struct lk_framebuffer *framebuffer);
int lk_simplefb_validate(const struct lk_framebuffer *framebuffer);
/* Describe one shared linear canvas fed to two horizontal scanout windows.
 * Windows may overlap. Geometry, format, stride and source address offsets
 * must agree; no controller registers or pixels are changed.
 */
int lk_simplefb_join_horizontal(const struct lk_framebuffer *left,
                                const struct lk_framebuffer *right,
                                lk_u32 width, struct lk_framebuffer *canvas);

/* Bind an already mapped scanout buffer without writing it. Caller establishes
 * ownership, address mapping, display scanout and cache visibility beforehand.
 */
int lk_simplefb_bind(struct lk_fb_console *console, const struct lk_framebuffer *framebuffer,
                     void *mapping, lk_u64 mapping_size, lk_u32 scale);
/* Cache is caller-owned, exclusive and outside the scanout mapping. Bind
 * detaches it; attaching invalidates readiness without clearing pixel scratch.
 */
int lk_simplefb_set_glyph_cache(struct lk_fb_console *console, struct lk_fb_glyph_cache *cache);
void lk_simplefb_clear(struct lk_fb_console *console);
/* First-paint startup: clear the top text row, publish its first output, then
 * clear the remaining background without erasing the visible banner. Normal
 * puts/flush completes this one-time initialization; bind still writes nothing.
 */
void lk_simplefb_begin(struct lk_fb_console *console);
/* Optional command-panel update. Called on complete lines and soft wraps;
 * ordinary continuously scanned simplefb needs no callback. Set before begin.
 * Callback must not call the console. Fragmented puts accumulate until a
 * newline/wrap. Explicit flush publishes a final partial line or clear.
 */
void lk_simplefb_set_present(struct lk_fb_console *console,
                             void (*present)(void *), void *context);
void lk_simplefb_flush(struct lk_fb_console *console);
/* Optional monotonic counter. Measurements exclude display waits from render
 * time; the clock must not log or access the console. Bind resets all stats.
 */
void lk_simplefb_set_clock(struct lk_fb_console *console, lk_u64 (*ticks)(void));
/* Optional scroll coalescing. interval_ticks is a monotonic-clock delta; 0
 * restores the immediate per-line scroll. Set after the clock and before
 * begin. While a burst is pending the newest line is still drawn in place;
 * the panel is shifted once when the batch fills or the interval expires.
 * Callers that idle must keep calling flush so the last lines are published.
 */
void lk_simplefb_set_scroll_batch(struct lk_fb_console *console, lk_u64 interval_ticks);
/* Drop queued text and deferred-scroll state without touching the panel.
 * A graphical owner that repainted the whole framebuffer uses this so an old
 * console burst can never scroll back over the new page. */
void lk_simplefb_discard_pending(struct lk_fb_console *console);
/* Suitable for lk_log_attach; single CPU, no allocation. Full screen scrolls
 * upward by one text row; it is never cleared between log messages.
 */
void lk_simplefb_puts(const char *text, void *context) __attribute__((visibility("hidden")));
