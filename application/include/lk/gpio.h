/* SPDX-License-Identifier: MIT */
#pragma once
#include <lk/types.h>
/* Caller serializes GPIO configuration against other owners of the bank. */
struct lk_gpio_io {
    void *context;
    lk_u32 (*read32)(void *,unsigned);
    void (*write32)(void *,unsigned,lk_u32);
    void (*delay_us)(void *,unsigned);
};
struct lk_gpio_state {unsigned pin,mode,direction,output,input;};
int lk_mtk_gpio_snapshot(const struct lk_gpio_io *,unsigned,struct lk_gpio_state *);
int lk_mtk_gpio_output(const struct lk_gpio_io *,unsigned,unsigned);
int lk_mtk_gpio_restore(const struct lk_gpio_io *,const struct lk_gpio_state *);
