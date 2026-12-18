#include <lk/text8.h>

/* Each glyph is an 8x8 cell; a 5x7 pattern is placed at columns 1..5, rows
 * 0..6, leaving one blank row/column.  Bit 7 is the leftmost pixel. */
#define R(a,b,c,d,e,f,g) { (unsigned char)((a)<<1), (unsigned char)((b)<<1), \
    (unsigned char)((c)<<1), (unsigned char)((d)<<1), (unsigned char)((e)<<1), \
    (unsigned char)((f)<<1), (unsigned char)((g)<<1), 0u }

static const unsigned char g_space[8] = {0,0,0,0,0,0,0,0};
static const unsigned char g_A[8] = R(0,0,0,0,0,0,0);
static const unsigned char g_B[8] = R(0b11110,0b10001,0b10001,0b11110,0b10001,0b10001,0b11110);
static const unsigned char g_C[8] = R(0b01110,0b10001,0b10000,0b10000,0b10000,0b10001,0b01110);
static const unsigned char g_D[8] = R(0b11110,0b10001,0b10001,0b10001,0b10001,0b10001,0b11110);
static const unsigned char g_E[8] = R(0b11111,0b10000,0b10000,0b11110,0b10000,0b10000,0b11111);
static const unsigned char g_F[8] = R(0b11111,0b10000,0b10000,0b11110,0b10000,0b10000,0b10000);
static const unsigned char g_G[8] = R(0b01110,0b10001,0b10000,0b10111,0b10001,0b10001,0b01111);
static const unsigned char g_H[8] = R(0b10001,0b10001,0b10001,0b11111,0b10001,0b10001,0b10001);
static const unsigned char g_I[8] = R(0b11111,0b00100,0b00100,0b00100,0b00100,0b00100,0b11111);
static const unsigned char g_K[8] = R(0b10001,0b10010,0b10100,0b11000,0b10100,0b10010,0b10001);
static const unsigned char g_L[8] = R(0b10000,0b10000,0b10000,0b10000,0b10000,0b10000,0b11111);
static const unsigned char g_M[8] = R(0b10001,0b11011,0b10101,0b10101,0b10001,0b10001,0b10001);
static const unsigned char g_N[8] = R(0b10001,0b11001,0b10101,0b10011,0b10001,0b10001,0b10001);
static const unsigned char g_O[8] = R(0b01110,0b10001,0b10001,0b10001,0b10001,0b10001,0b01110);
static const unsigned char g_P[8] = R(0b11110,0b10001,0b10001,0b11110,0b10000,0b10000,0b10000);
static const unsigned char g_S[8] = R(0b01111,0b10000,0b10000,0b01110,0b00001,0b00001,0b11110);
static const unsigned char g_U[8] = R(0b10001,0b10001,0b10001,0b10001,0b10001,0b10001,0b01110);
static const unsigned char g_Y[8] = R(0b10001,0b10001,0b01010,0b00100,0b00100,0b00100,0b00100);
static const unsigned char g_0[8] = R(0b01110,0b10011,0b10101,0b11001,0b10001,0b10001,0b01110);
static const unsigned char g_1[8] = R(0b00100,0b01100,0b00100,0b00100,0b00100,0b00100,0b01110);
static const unsigned char g_2[8] = R(0b01110,0b10001,0b00001,0b00010,0b00100,0b01000,0b11111);
static const unsigned char g_5[8] = R(0b11111,0b10000,0b10000,0b11110,0b00001,0b00001,0b11110);
static const unsigned char g_9[8] = R(0b01111,0b10001,0b10001,0b01111,0b00001,0b00001,0b01110);

static const unsigned char *glyph8(char ch)
{
    switch (ch) {
        case ' ': return g_space;
        case 'B': return g_B; case 'C': return g_C; case 'D': return g_D;
        case 'E': return g_E; case 'F': return g_F; case 'G': return g_G;
        case 'H': return g_H; case 'I': return g_I; case 'K': return g_K;
        case 'L': return g_L; case 'M': return g_M; case 'N': return g_N;
        case 'O': return g_O; case 'P': return g_P; case 'S': return g_S;
        case 'U': return g_U; case 'Y': return g_Y;
        case '0': return g_0; case '1': return g_1; case '2': return g_2;
        case '5': return g_5; case '9': return g_9;
        default: return g_A;
    }
}

unsigned lk_text8_width(const char *text)
{
    unsigned n = 0;
    if (text) while (text[n]) ++n;
    return n * LK_TEXT8_WIDTH;
}

unsigned lk_text8_glyph_count(const char *lines, unsigned line_stride,
                              unsigned line_count)
{
    unsigned n = 0;
    if (!lines || !line_stride) return 0;
    for (unsigned i = 0; i < line_count; ++i) {
        const char *line = lines + (lk_u64)i * line_stride;
        for (unsigned x = 0; line[x]; ++x) if (line[x] != ' ') ++n;
    }
    return n;
}

static int fb_bytes(const struct lk_fb_console *c)
{
    if (!c || !c->pixels) return 0;
    if (c->framebuffer.format == LK_PIXEL_RGB565) return 2;
    if (c->framebuffer.format < LK_PIXEL_XRGB8888 ||
        c->framebuffer.format > LK_PIXEL_BGRA8888) return 0;
    return 4;
}

static void fb_store(const struct lk_fb_console *c, int x, int y, lk_u32 value, int bytes)
{
    if (x < 0 || y < 0 || x >= (int)c->framebuffer.width ||
        y >= (int)c->framebuffer.height) return;
    volatile unsigned char *p = c->pixels +
        (lk_u64)y * c->framebuffer.stride + (lk_u64)x * bytes;
    if (bytes == 4) *(volatile lk_u32 *)p = value;
    else *(volatile unsigned short *)p = (unsigned short)value;
}

static lk_u32 read_pixel(const struct lk_fb_console *c, int x, int y, int bytes)
{
    const volatile unsigned char *p = c->pixels +
        (lk_u64)y * c->framebuffer.stride + (lk_u64)x * bytes;
    if (bytes == 4) return *(const volatile lk_u32 *)p;
    return *(const volatile unsigned short *)p;
}

int lk_text8_draw(struct lk_fb_console *console, int x, int y, const char *text,
                  lk_u32 fg)
{
    if (!console || !text) return -1;
    int bytes = fb_bytes(console);
    if (!bytes) return -2;
    for (unsigned i = 0; text[i]; ++i) {
        const unsigned char *g = glyph8(text[i]);
        for (int gy = 0; gy < LK_TEXT8_HEIGHT; ++gy)
            for (int gx = 0; gx < LK_TEXT8_WIDTH; ++gx)
                if (g[gy] & (0x80u >> gx))
                    fb_store(console, x + (int)i * LK_TEXT8_WIDTH + gx,
                             y + gy, fg, bytes);
    }
    return 0;
}

static lk_u32 pixel_crc(const struct lk_fb_console *c, int bytes)
{
    lk_u32 crc = 0xFFFFFFFFu;
    for (unsigned y = 0; y < c->framebuffer.height; ++y)
        for (unsigned x = 0; x < c->framebuffer.width; ++x) {
            lk_u32 v = read_pixel(c, (int)x, (int)y, bytes);
            for (unsigned i = 0; i < 4; ++i) {
                crc ^= (v >> (i * 8)) & 0xff;
                for (unsigned b = 0; b < 8; ++b)
                    crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
            }
        }
    return ~crc;
}

int lk_text8_verify_region(const struct lk_fb_console *console,
                           int x, int y, const char *lines, unsigned line_stride,
                           unsigned line_count, lk_u32 fg, lk_u32 bg,
                           lk_u32 *mismatch, lk_u32 *crc, lk_u32 *glyphs)
{
    if (!console || !lines || !line_stride || !mismatch || !crc || !glyphs) return -1;
    int bytes = fb_bytes(console);
    if (!bytes) return -2;
    lk_u32 bad = 0, n = 0;
    for (unsigned row = 0; row < line_count; ++row) {
        const char *line = lines + (lk_u64)row * line_stride;
        for (unsigned col = 0; line[col]; ++col) {
            const unsigned char *g = glyph8(line[col]);
            if (line[col] != ' ') ++n;
            for (int gy = 0; gy < LK_TEXT8_HEIGHT; ++gy)
                for (int gx = 0; gx < LK_TEXT8_WIDTH; ++gx) {
                    int px = x + (int)col * LK_TEXT8_WIDTH + gx;
                    int py = y + (int)row * LK_TEXT8_HEIGHT + gy;
                    if (px < 0 || py < 0 || px >= (int)console->framebuffer.width ||
                        py >= (int)console->framebuffer.height) continue;
                    lk_u32 want = (g[gy] & (0x80u >> gx)) ? fg : bg;
                    lk_u32 got = read_pixel(console, px, py, bytes);
                    if (bytes == 2) want &= 0xffffu;
                    if (got != want) ++bad;
                }
        }
    }
    *mismatch = bad; *glyphs = n; *crc = pixel_crc(console, bytes);
    return bad ? -3 : 0;
}
