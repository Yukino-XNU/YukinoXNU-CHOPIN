#include <lk/simplefb_draw.h>
#include <lk/font.h>

static unsigned bpp(enum lk_pixel_format format)
{
    return format == LK_PIXEL_RGB565 ? 2 : 4;
}

static lk_u32 pack_color(enum lk_pixel_format format, lk_u32 rgb)
{
    if (format == LK_PIXEL_RGB565)
        return ((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x7e0) | ((rgb >> 3) & 0x1f);
    if (format == LK_PIXEL_XBGR8888 || format == LK_PIXEL_ABGR8888)
        return 0xff000000U | ((rgb & 255) << 16) | (rgb & 0xff00) | ((rgb >> 16) & 255);
    if (format == LK_PIXEL_RGBA8888) return (rgb << 8) | 255;
    if (format == LK_PIXEL_BGRA8888)
        return ((rgb & 255) << 24) | ((rgb & 0xff00) << 8) | ((rgb >> 16) << 8) | 255;
    return 0xff000000U | rgb;
}

static void store_pixel(volatile unsigned char *p, unsigned bytes, lk_u32 value)
{
    if (bytes == 4 && !((lk_uptr)p & 3)) *(volatile lk_u32 *)p = value;
    else if (bytes == 2 && !((lk_uptr)p & 1)) *(volatile unsigned short *)p = (unsigned short)value;
    else for (unsigned i = 0; i < bytes; ++i) p[i] = (unsigned char)(value >> (8 * i));
}

static lk_u32 mix(lk_u32 fg, lk_u32 bg, unsigned coverage)
{
    unsigned fr = (fg >> 16) & 255, fg8 = (fg >> 8) & 255, fb = fg & 255;
    unsigned br = (bg >> 16) & 255, bg8 = (bg >> 8) & 255, bb = bg & 255;
    unsigned r = (fr * coverage + br * (255 - coverage) + 127) / 255;
    unsigned g = (fg8 * coverage + bg8 * (255 - coverage) + 127) / 255;
    unsigned b = (fb * coverage + bb * (255 - coverage) + 127) / 255;
    return r << 16 | g << 8 | b;
}

static int clip(struct lk_fb_console *c, int *x, int *y, int *w, int *h)
{
    if (!c || !c->pixels) return 0;
    int width = (int)c->framebuffer.width, height = (int)c->framebuffer.height;
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > width) *w = width - *x;
    if (*y + *h > height) *h = height - *y;
    return *w > 0 && *h > 0;
}

static void fill_span(volatile unsigned char *p, int count, unsigned bytes, lk_u32 value)
{
    if (bytes == 4 && !((lk_uptr)p & 3)) {
        volatile lk_u32 *q = (volatile lk_u32 *)p;
        for (int i = 0; i < count; ++i) q[i] = value;
    } else if (bytes == 2 && !((lk_uptr)p & 1)) {
        volatile unsigned short *q = (volatile unsigned short *)p;
        for (int i = 0; i < count; ++i) q[i] = (unsigned short)value;
    } else {
        for (int i = 0; i < count; ++i) store_pixel(p + (lk_u64)i * bytes, bytes, value);
    }
}

void lk_fb_fill_rect(struct lk_fb_console *c, int x, int y, int w, int h,
                     lk_u32 rgb)
{
    if (!clip(c, &x, &y, &w, &h)) return;
    unsigned bytes = bpp(c->framebuffer.format);
    lk_u32 value = pack_color(c->framebuffer.format, rgb);
    for (int row = 0; row < h; ++row) {
        volatile unsigned char *p = c->pixels +
            (lk_u64)(y + row) * c->framebuffer.stride + (lk_u64)x * bytes;
        fill_span(p, w, bytes, value);
    }
}

void lk_fb_fill_round_rect(struct lk_fb_console *c, int x, int y, int w, int h,
                           int radius, lk_u32 rgb, lk_u32 bg)
{
    if (radius < 0) radius = 0;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    int cx = x, cy = y, cw = w, ch = h;
    if (!clip(c, &cx, &cy, &cw, &ch)) return;
    unsigned bytes = bpp(c->framebuffer.format);
    lk_u32 value = pack_color(c->framebuffer.format, rgb);
    lk_u32 edge = pack_color(c->framebuffer.format, mix(rgb, bg, 128));
    int rr = radius * radius, ri = (radius - 1) * (radius - 1);
    for (int py = 0; py < ch; ++py) {
        int ay = cy + py;
        volatile unsigned char *p = c->pixels +
            (lk_u64)ay * c->framebuffer.stride + (lk_u64)cx * bytes;
        for (int px = 0; px < cw; ++px) {
            int ax = cx + px, ox = 0, oy = 0;
            if (ax < x + radius) ox = x + radius - ax;
            else if (ax >= x + w - radius) ox = ax - (x + w - radius - 1);
            if (ay < y + radius) oy = y + radius - ay;
            else if (ay >= y + h - radius) oy = ay - (y + h - radius - 1);
            if (ox || oy) {
                int d2 = ox * ox + oy * oy;
                if (d2 > rr) continue;
                store_pixel(p + (lk_u64)px * bytes, bytes, d2 >= ri ? edge : value);
            } else {
                store_pixel(p + (lk_u64)px * bytes, bytes, value);
            }
        }
    }
}

void lk_fb_draw_mask(struct lk_fb_console *c, int x, int y, int w, int h,
                     const unsigned char *alpha, unsigned alpha_w,
                     unsigned alpha_h, lk_u32 fg, lk_u32 bg)
{
    if (!c || !c->pixels || !alpha || !alpha_w || !alpha_h || w <= 0 || h <= 0)
        return;
    unsigned bytes = bpp(c->framebuffer.format);
    lk_u32 palette[256];
    for (unsigned a = 0; a < 256; ++a)
        palette[a] = pack_color(c->framebuffer.format, mix(fg, bg, a));
    for (int py = 0; py < h; ++py) {
        int ay = y + py;
        if (ay < 0 || ay >= (int)c->framebuffer.height) continue;
        unsigned sy = (unsigned)py * alpha_h / (unsigned)h;
        for (int px = 0; px < w; ++px) {
            int ax = x + px;
            if (ax < 0 || ax >= (int)c->framebuffer.width) continue;
            unsigned sx = (unsigned)px * alpha_w / (unsigned)w;
            unsigned a = alpha[sy * alpha_w + sx];
            if (!a) continue;
            store_pixel(c->pixels + (lk_u64)ay * c->framebuffer.stride +
                        (lk_u64)ax * bytes, bytes, palette[a]);
        }
    }
}

void lk_fb_draw_gray_circle(struct lk_fb_console *c, int cx, int cy,
                            int diameter, const unsigned char *gray,
                            unsigned size, lk_u32 ring)
{
    if (!c || !c->pixels || !gray || !size || diameter <= 0) return;
    unsigned bytes = bpp(c->framebuffer.format);
    int r = diameter / 2;
    int rr = r * r, ring_in = (r - 2) * (r - 2);
    for (int dy = -r; dy <= r; ++dy) {
        int ay = cy + dy;
        if (ay < 0 || ay >= (int)c->framebuffer.height) continue;
        for (int dx = -r; dx <= r; ++dx) {
            int d2 = dx * dx + dy * dy;
            if (d2 > rr) continue;
            int ax = cx + dx;
            if (ax < 0 || ax >= (int)c->framebuffer.width) continue;
            unsigned sx = (unsigned)((dx + r) * (int)size / diameter);
            unsigned sy = (unsigned)((dy + r) * (int)size / diameter);
            if (sx >= size) sx = size - 1;
            if (sy >= size) sy = size - 1;
            unsigned v = gray[sy * size + sx];
            lk_u32 color = d2 >= ring_in ? ring : (v << 16 | v << 8 | v);
            store_pixel(c->pixels + (lk_u64)ay * c->framebuffer.stride +
                        (lk_u64)ax * bytes, bytes,
                        pack_color(c->framebuffer.format, color));
        }
    }
}

int lk_fb_text_height(unsigned scale)
{
    return (int)(LK_FONT_HEIGHT * scale);
}

int lk_fb_text_width(const char *text, unsigned scale)
{
    if (!text) return 0;
    int count = 0;
    while (text[count] && text[count] != '\n') ++count;
    return count * (int)(LK_FONT_WIDTH * scale);
}

void lk_fb_draw_text(struct lk_fb_console *c, int x, int y, const char *text,
                     lk_u32 fg, lk_u32 bg, unsigned scale)
{
    if (!c || !c->pixels || !text || !scale) return;
    unsigned bytes = bpp(c->framebuffer.format);
    lk_u32 palette[256];
    for (unsigned a = 0; a < 256; ++a)
        palette[a] = pack_color(c->framebuffer.format, mix(fg, bg, a));
    int cx = x, cy = y;
    for (; *text; ++text) {
        unsigned char ch = (unsigned char)*text;
        if (ch == '\n') {
            cx = x;
            cy += (int)(LK_FONT_HEIGHT * scale);
            continue;
        }
        if (ch < 32 || ch > 126) {
            cx += (int)(LK_FONT_WIDTH * scale);
            continue;
        }
        unsigned glyph = ch - 32;
        for (unsigned gy = 0; gy < LK_FONT_HEIGHT; ++gy) {
            for (unsigned gx = 0; gx < LK_FONT_WIDTH; ++gx) {
                unsigned a = lk_font_alpha[glyph][gy][gx];
                if (!a) continue;
                for (unsigned sy = 0; sy < scale; ++sy) {
                    int py = cy + (int)(gy * scale + sy);
                    if (py < 0 || py >= (int)c->framebuffer.height) continue;
                    for (unsigned sx = 0; sx < scale; ++sx) {
                        int px = cx + (int)(gx * scale + sx);
                        if (px < 0 || px >= (int)c->framebuffer.width) continue;
                        store_pixel(c->pixels +
                            (lk_u64)py * c->framebuffer.stride + (lk_u64)px * bytes,
                            bytes, palette[a]);
                    }
                }
            }
        }
        cx += (int)(LK_FONT_WIDTH * scale);
    }
}
