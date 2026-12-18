#pragma once
#include <lk/simplefb.h>
/* Distinct mapped, owned 32-bit buffers. Rectangles clip at both boundaries.
 * Returns 1 when pixels changed, 0 when wholly clipped, -1 for bad metadata.
 * ARGB/ABGR sources use premultiplied alpha when blend is nonzero. */
int lk_fb_blit(const struct lk_framebuffer *dst,const struct lk_framebuffer *src,
               int sx,int sy,int dx,int dy,int width,int height,int blend);
/* Nearest-neighbour source/destination rectangles. Clipping keeps the original
 * scale origin. Equal sizes use the row-copy fast path above. */
int lk_fb_blit_scaled(const struct lk_framebuffer *dst,const struct lk_framebuffer *src,
                     int sx,int sy,int sw,int sh,int dx,int dy,int dw,int dh,int blend);
int lk_fb_blit_xr10_scaled(const struct lk_framebuffer *dst,const struct lk_framebuffer *src,
                           int sx,int sy,int sw,int sh,int dx,int dy,int dw,int dh);
