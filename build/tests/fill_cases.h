#pragma once
#include <lk/simplefb.h>

/* Shared host/native fixture: compare every byte, including padding/canaries,
 * against an independent scalar background fill. No libc or MMIO required.
 */
static int bulk_fill_cases(void)
{
    static unsigned char actual[4800], expected[4800];
    static const unsigned char colors[][4] = {
        {0x20,0x18,0x10,0xff}, {0x20,0x18,0x10,0xff},
        {0x10,0x18,0x20,0xff}, {0x10,0x18,0x20,0xff},
        {0xc4,0x10,0,0}, {0xff,0x20,0x18,0x10}, {0xff,0x10,0x18,0x20},
    };
    static const lk_u32 widths[] = {15,31,32,33}, padding[] = {0,4,17};
    for (lk_u32 format = 1; format <= 7; ++format)
    for (lk_u32 offset = 0; offset < 8; ++offset)
    for (lk_u32 w = 0; w < 4; ++w)
    for (lk_u32 p = 0; p < 3; ++p) {
        lk_u32 bytes = format == LK_PIXEL_RGB565 ? 2 : 4;
        lk_u32 stride = widths[w] * bytes + padding[p];
        struct lk_framebuffer fb = {.base = 0x1000, .width = widths[w],
            .height = LK_FONT_HEIGHT, .stride = stride,
            .size = (lk_u64)stride * LK_FONT_HEIGHT, .format = format};
        for (lk_u32 i = 0; i < sizeof(actual); ++i) actual[i] = expected[i] = 0xa5;
        for (lk_u32 y = 0; y < fb.height; ++y)
            for (lk_u32 x = 0; x < fb.width; ++x)
                for (lk_u32 b = 0; b < bytes; ++b)
                    expected[16 + offset + y * stride + x * bytes + b] = colors[format - 1][b];
        struct lk_fb_console console;
        if (lk_simplefb_bind(&console, &fb, actual + 16 + offset, fb.size, 1)) return -1;
        lk_simplefb_clear(&console);
        for (lk_u32 i = 0; i < sizeof(actual); ++i)
            if (actual[i] != expected[i]) return -1;
    }
    return 0;
}
