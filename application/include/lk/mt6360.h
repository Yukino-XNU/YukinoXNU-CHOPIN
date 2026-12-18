#pragma once
#include <lk/power.h>

struct lk_mt6360_diag {
    unsigned dev_info;
    unsigned chg_stat1;
    unsigned chrdet_stat;
    unsigned chg_stat_reg;
    unsigned chg_ctrl2;
    unsigned chg_ctrl3;
    unsigned chg_ctrl7;
    unsigned usb_status1;
};

/* Strictly read-only MT6360 PMU/charger probes; never alters charger or USB state. */
int lk_mt6360_identify(const struct lk_power_bus *bus, unsigned address, unsigned *dev_info_out);
int lk_mt6360_poll_ro(const struct lk_power_bus *bus, unsigned address,
                      struct lk_battery_sample *sample, struct lk_mt6360_diag *diag_out);
/* Bounded MT6360 charging-current target update (read-modify-write + verify). */
int lk_mt6360_tune_charge(const struct lk_power_bus *bus, unsigned address,
                          struct lk_battery_sample *sample, struct lk_mt6360_diag *diag_out);
