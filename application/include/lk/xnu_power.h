#pragma once
#include <lk/power.h>
/* Native-only entry points. Zero means a complete measured hardware sample. */
int yukino_power_open(void);
int yukino_power_sample(struct lk_battery_sample *);
/* Optional measured-state overlay; framebuffer workloop performs all draws. */
void yukino_ui_power(const char *,const char *);
int yukino_i2c_open(unsigned slot,lk_u64 base,lk_u64 clock,unsigned gate,
    unsigned scl,unsigned sda,unsigned mode,struct lk_power_bus *);
