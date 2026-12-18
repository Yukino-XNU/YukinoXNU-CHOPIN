#pragma once
#include <lk/simplefb.h>

/* Small, allocation-free 2D layer for the already-bound LK framebuffer.
 * Coordinates are native pixels; all operations clip to the scanout. */
void lk_fb_fill_rect(struct lk_fb_console *c, int x, int y, int w, int h,
                     lk_u32 rgb);
/* radius is in pixels; the 1-pixel outer corner blends with bg. */
void lk_fb_fill_round_rect(struct lk_fb_console *c, int x, int y, int w, int h,
                           int radius, lk_u32 rgb, lk_u32 bg);
/* Draws the embedded 15x30 glyphs at an integer scale. bg is the solid
 * colour behind the text; coverage blending stays local, no destination read. */
void lk_fb_draw_text(struct lk_fb_console *c, int x, int y, const char *text,
                     lk_u32 fg, lk_u32 bg, unsigned scale);
/* Alpha mask scaled to w/h. Used for the draft avatar labels and SVG icons. */
void lk_fb_draw_mask(struct lk_fb_console *c, int x, int y, int w, int h,
                     const unsigned char *alpha, unsigned alpha_w,
                     unsigned alpha_h, lk_u32 fg, lk_u32 bg);
/* Circular grayscale image (square source, size x size) with a narrow ring. */
void lk_fb_draw_gray_circle(struct lk_fb_console *c, int cx, int cy,
                            int diameter, const unsigned char *gray,
                            unsigned size, lk_u32 ring);
int lk_fb_text_width(const char *text, unsigned scale);
int lk_fb_text_height(unsigned scale);
