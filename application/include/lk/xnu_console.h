#pragma once
#include <lk/simplefb.h>
/* Hardware bridge only. XNU's native vc console owns pixels/font/scrolling. */
typedef void *(*yukino_console_mapper)(lk_u64, lk_u64, int);
int yukino_console_prepare(yukino_console_mapper);
int yukino_console_activate(void);
int yukino_console_ready(void);
int yukino_console_present(void);
int yukino_display_prepare(yukino_console_mapper);
int yukino_display_activate(const struct lk_framebuffer *);
int yukino_display_present(void);
int yukino_display_platform_tune(void (*delay_ms)(unsigned));
int yukino_console_framebuffer(struct lk_framebuffer *);
int yukino_console_graphics_active(void);
void yukino_console_set_graphics(int);
int yukino_console_tee_serial(void);
