#pragma once
#include <lk/types.h>
#define LK_TOUCH_CONTACTS 10
struct lk_touch_frame {lk_u32 mask;lk_u16 x[LK_TOUCH_CONTACTS],y[LK_TOUCH_CONTACTS];};
struct lk_goodix {
    void *context;
    int (*transfer)(void *,const unsigned char *,unsigned char *,lk_u32);
    lk_u32 event_addr, command_addr, esd_addr, config_id;
    lk_u16 max_x,max_y;
    unsigned prefix;
    /* Last packet evidence, including failures; not a synthetic input event. */
    unsigned char header[8], point[8], request;
    char product[9];
};
int lk_goodix_open(struct lk_goodix *);
/* 1 valid frame; 0 no new frame; negative protocol/transport failure. */
int lk_goodix_poll(struct lk_goodix *,struct lk_touch_frame *);
int lk_goodix_feed_esd(struct lk_goodix *);
int lk_goodix_info(struct lk_goodix *,const unsigned char *,lk_u32);
int lk_goodix_frame(struct lk_goodix *,const unsigned char *,lk_u32,struct lk_touch_frame *);
