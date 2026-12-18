#pragma once
#include <lk/goodix.h>
int yukino_touch_open(void (*delay_ms)(unsigned));
int yukino_touch_poll(struct lk_touch_frame *);
void yukino_touch_bounds(lk_u32 *,lk_u32 *);
/* Independent atomic counters: diagnostics, not input events or a snapshot
 * transaction. Only the opt-in native framebuffer overlay reads these. */
struct lk_touch_diagnostics {
    int ready,status;
    lk_u32 irq,polls,packets,frames,rejected,flags,point,x,y,request;
};
void yukino_touch_diagnostics(struct lk_touch_diagnostics *);
void yukino_hid_touch_diagnostics(lk_u32 *clients,lk_u32 *events);
