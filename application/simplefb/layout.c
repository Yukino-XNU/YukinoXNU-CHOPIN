#include <lk/simplefb.h>
#include <lk/memory_map.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

int lk_simplefb_validate(const struct lk_framebuffer *fb)
{
    if (!fb || fb->format < LK_PIXEL_XRGB8888 || fb->format > LK_PIXEL_BGRA8888 ||
        !fb->base || !fb->size || fb->size > ~(lk_u64)0 - fb->base ||
        fb->width < LK_FONT_WIDTH || fb->height < LK_FONT_HEIGHT || fb->width > 8192 || fb->height > 8192 ||
        fb->stride > 1024 * 1024 || fb->size > 256ULL * 1024 * 1024 ||
        fb->stride < fb->width * (fb->format == LK_PIXEL_RGB565 ? 2U : 4U) ||
        (lk_u64)fb->stride * fb->height > fb->size) return -1;
    return 0;
}

int lk_simplefb_join_horizontal(const struct lk_framebuffer *left,
                                const struct lk_framebuffer *right,
                                lk_u32 width, struct lk_framebuffer *canvas)
{
    if (!canvas || lk_simplefb_validate(left) || lk_simplefb_validate(right) ||
        left->height != right->height || left->stride != right->stride ||
        left->format != right->format || width <= left->width || width <= right->width ||
        width > left->width + right->width) return -1;
    lk_u32 bytes = left->format == LK_PIXEL_RGB565 ? 2 : 4;
    lk_u64 offset = (lk_u64)(width - right->width) * bytes;
    if (offset > ~(lk_u64)0 - left->base || right->base != left->base + offset) return -1;
    struct lk_framebuffer result = *left;
    result.width = width;
    if (lk_simplefb_validate(&result)) return -1;
    struct lk_memory_range backing = {result.base, result.size};
    struct lk_memory_range visible = {right->base,
        (lk_u64)(right->height - 1) * right->stride + (lk_u64)right->width * bytes};
    if (!lk_memory_range_contains(&backing, &visible)) return -1;
    *canvas = result;
    return 0;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
