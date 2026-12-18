#pragma once
#include <lk/simplefb.h>

#define LK_TEXT8_WIDTH 8
#define LK_TEXT8_HEIGHT 8

/* Minimal 8x8 cell, 5x7 glyph font used only for the bounded CHOPIN text
 * console.  Reuses the official framebuffer descriptor and drawing console;
 * all coordinates are clipped to the bound console. */
int lk_text8_draw(struct lk_fb_console *console, int x, int y, const char *text,
                  lk_u32 fg);
int lk_text8_verify_region(const struct lk_fb_console *console,
                           int x, int y, const char *lines, unsigned line_stride,
                           unsigned line_count, lk_u32 fg, lk_u32 bg,
                           lk_u32 *mismatch, lk_u32 *crc, lk_u32 *glyphs);
unsigned lk_text8_glyph_count(const char *lines, unsigned line_stride,
                              unsigned line_count);
unsigned lk_text8_width(const char *text);
