#include <lk/xnu_console.h>
/* M23B CHOPIN minimal display adapter: no panel/GPU MMIO until CHOPIN
 * display-resource evidence exists.  The XNU console falls back to its
 * test RAM canvas path when these return an error. */
int yukino_display_prepare(yukino_console_mapper map) { (void)map; return -1; }
int yukino_display_activate(const struct lk_framebuffer *fb) { (void)fb; return -1; }
int yukino_display_present(void) { return -1; }

int yukino_display_platform_tune(void (*delay_ms)(unsigned)) { (void)delay_ms; return 0; }
