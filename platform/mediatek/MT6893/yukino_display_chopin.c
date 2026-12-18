#include <lk/xnu_console.h>
#include <mach/vm_types.h>
#include <pexpert/device_tree.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static volatile unsigned char *g_pixels;
static lk_u64 g_base, g_size;
static struct lk_framebuffer g_fb;
static int g_active;

static int same_string(const void *p, unsigned n, const char *s)
{
    const char *c = p;
    unsigned i = 0;
    while (i < n && s[i] && c[i] == s[i]) i++;
    return i < n && c[i] == 0 && s[i] == 0;
}

int yukino_display_prepare(yukino_console_mapper map)
{
    DTEntry node; const void *value; unsigned size;
    if (!map) return -1;
    if (SecureDTLookupEntry(NULL, "/yukino-framebuffer", &node) != kSuccess) return -1;
    if (SecureDTGetProperty(node, "compatible", &value, &size) != kSuccess ||
        !same_string(value, size, "yukino,ram-framebuffer")) return -1;
    if (SecureDTGetProperty(node, "reg", &value, &size) != kSuccess || size < 16) return -1;
    const lk_u64 *reg = value;
    if (!reg[0] || reg[1] < 4) return -1;
    g_pixels = (volatile unsigned char *)map(reg[0], reg[1], 1);
    if (!g_pixels) return -1;
    g_base = reg[0]; g_size = reg[1]; g_active = 0;
    return 0;
}

int yukino_display_activate(const struct lk_framebuffer *fb)
{
    if (!g_pixels || !fb) return -1;
    if (fb->base != g_base || fb->size > g_size || !fb->width || !fb->height ||
        fb->stride < fb->width * 4) return -1;
    g_fb = *fb; g_active = 1;
    return 0;
}

int yukino_display_present(void)
{
    return g_active ? 0 : -1;
}

int yukino_display_platform_tune(void (*delay_ms)(unsigned))
{
    (void)delay_ms;
    return 0;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
