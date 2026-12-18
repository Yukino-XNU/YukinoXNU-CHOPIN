/* SPDX-License-Identifier: GPL-2.0-only
 * Read-only MT6360 PMU/Charger register protocol from chopin-kernel.
 * Performs zero I2C writes so bootloader charger and pearl_usb USB0 state
 * remain untouched.
 */
#include <lk/mt6360.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

__attribute__((noinline))
static int reg_read8(const struct lk_power_bus *b, unsigned a, unsigned reg, unsigned *out)
{
    unsigned char cmd = (unsigned char)reg, val = 0;
    if (!b || !b->transfer || !out || b->transfer(b->context, a, &cmd, 1, &val, 1) != 0)
        return -1;
    *out = val;
    return 0;
}

int lk_mt6360_identify(const struct lk_power_bus *b, unsigned address, unsigned *dev_info_out)
{
    unsigned id = 0;
    if (reg_read8(b, address, 0x00U, &id) != 0 || (id & 0xf0U) != 0x50U)
        return -1;
    if (dev_info_out)
        *dev_info_out = id;
    return 0;
}

int lk_mt6360_poll_ro(const struct lk_power_bus *b, unsigned address,
                      struct lk_battery_sample *s, struct lk_mt6360_diag *diag_out)
{
    static const unsigned char regs[8] = {0x00U, 0xe0U, 0xe7U, 0x4aU, 0x12U, 0x13U, 0x17U, 0x27U};
    unsigned v[8] = {0};

    if (!b || !b->transfer || !s)
        return -1;
    for (unsigned i = 0; i < 8U; ++i) {
        if (reg_read8(b, address, regs[i], &v[i]) != 0)
            return -1;
        if (i == 0U && (v[0] & 0xf0U) != 0x50U)
            return -1;
    }

    unsigned pwr_rdy = (v[1] & 0x80U) != 0U;
    unsigned chrdet_ext = (v[2] & 0x10U) != 0U;
    unsigned chg_stat = (v[3] >> 6) & 0x03U;
    unsigned chg_en = (v[4] & 0x01U) != 0U;

    s->external = (pwr_rdy || chrdet_ext) ? 1U : 0U;
    s->charger_state = chg_stat;
    s->charger_enabled = chg_en;
    s->bc12_port = (v[7] >> 4) & 0x07U;
    s->charger_top = v[4];
    s->charger_aicr = v[5];
    s->input_limit_ma = 100U + ((v[5] >> 2) & 0x3fU) * 50U;
    s->charge_limit_ma = 100U + ((v[6] >> 2) & 0x3fU) * 100U;
    if (s->external && chg_stat == 2U)
        s->full = 1U;
    s->charge_inhibit = !s->external ? LK_CHARGE_NO_INPUT :
                        (chg_stat == 3U ? LK_CHARGE_FAULT : 0U);
    s->charging = (s->external && !s->full &&
                   (chg_stat == 1U || (chg_en && s->current_ma > 0))) ? 1U : 0U;

    if (diag_out) {
        diag_out->dev_info = v[0];
        diag_out->chg_stat1 = v[1];
        diag_out->chrdet_stat = v[2];
        diag_out->chg_stat_reg = v[3];
        diag_out->chg_ctrl2 = v[4];
        diag_out->chg_ctrl3 = v[5];
        diag_out->chg_ctrl7 = v[6];
        diag_out->usb_status1 = v[7];
    }
    return 0;
}


__attribute__((noinline))
static int lk_mt6360_wr(const struct lk_power_bus *b, unsigned a, unsigned reg, unsigned mask, unsigned val)
{
    unsigned old = 0, ver = 0;
    if (reg_read8(b, a, reg, &old))
        return -1;
    unsigned char d[2] = {(unsigned char)reg, (unsigned char)((old & ~mask) | (val & mask))};
    if (d[1] != old && b->transfer(b->context, a, d, 2, 0, 0))
        return -1;
    return (reg_read8(b, a, reg, &ver) || ((ver ^ d[1]) & mask)) ? -1 : 0;
}

int lk_mt6360_tune_charge(const struct lk_power_bus *b, unsigned a,
                          struct lk_battery_sample *s, struct lk_mt6360_diag *diag_out)
{
    static const unsigned char regs[4] = {0x16U, 0x12U, 0x13U, 0x17U};
    static const unsigned char mask[4] = {0xfeU, 0x0dU, 0xfcU, 0xfcU};
    if (!b || !b->transfer || !s || !s->external || s->full || s->charge_inhibit == LK_CHARGE_FAULT)
        return 0;
    unsigned cold_hot = (s->temperature_decic <= 0 || s->temperature_decic >= 450);
    unsigned fast = (!cold_hot && s->bc12_port >= 3U && s->bc12_port <= 5U);
    unsigned vals[4] = {0x0aU, 0x09U, fast ? 0x98U : (cold_hot ? 0x20U : 0x70U), fast ? 0x4cU : (cold_hot ? 0x10U : 0x38U)};
    for (unsigned i = 0; i < 4U; ++i)
        if (lk_mt6360_wr(b, a, regs[i], mask[i], vals[i]))
            return -1;
    return lk_mt6360_poll_ro(b, a, s, diag_out);
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
