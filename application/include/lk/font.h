#pragma once

#define LK_FONT_WIDTH 15U
#define LK_FONT_HEIGHT 30U
#define LK_FONT_DEFAULT_SCALE 1U
#define LK_FONT_NAME "Yukino Mono 24px"

/* Embedded printable ASCII U+0020..U+007E, linear grayscale coverage 0..255.
 * Glyphs are rasterized before compilation; no font parser runs on the phone.
 */
extern const unsigned char lk_font_alpha[95][LK_FONT_HEIGHT][LK_FONT_WIDTH]
    __attribute__((visibility("hidden")));
extern const char lk_font_license[] __attribute__((visibility("hidden")));
