/* Chopin (MT6893) power wiring: i2c0 bq27z561@55 + i2c5 mt6360@34 (read-only). */
#include <lk/xnu_power.h>
#include <lk/mt6360.h>
#include <pexpert/device_tree.h>
#include <libkern/libkern.h>
#include <string.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

extern lk_u32 yukino_mt6893_i2c_pack(unsigned slot);

static struct lk_power_bus gauge_bus, charger_bus;
static unsigned char ready, charger_ok, open_stage;
static struct lk_battery_sample last_sample;
static struct lk_mt6360_diag last_mt_diag;
static unsigned last_mt_id, sample_ok_cnt, sample_err_cnt;

static void apply_charger(struct lk_battery_sample *s)
{
    struct lk_mt6360_diag d = {0};
    if (charger_ok && lk_mt6360_poll_ro(&charger_bus, 0x34U, s, &d) == 0) {
        if (s->external && !s->full && s->charge_inhibit != LK_CHARGE_FAULT)
            (void)lk_mt6360_tune_charge(&charger_bus, 0x34U, s, &d);
        last_mt_diag = d;
        return;
    }
    s->external = (s->current_ma > 0);
    s->charging = (s->external && !s->full);
    s->charge_inhibit = s->external ? 0U : LK_CHARGE_NO_INPUT;
}

void yukino_chopin_power_diag(char *buf, size_t cap)
{
    if (!buf || !cap)
        return;
    snprintf(buf, cap,
             "st=%u mt=%u(%02x) s1=%02x cd=%02x cs=%02x u=%02x ext=%u chg=%u "
             "%u%% %umV %dmA T=%d cap=%u/%u/%u cyc=%u ok=%u/%u i0=%08x i5=%08x",
             open_stage, charger_ok, last_mt_id, last_mt_diag.chg_stat1,
             last_mt_diag.chrdet_stat, last_mt_diag.chg_stat_reg, last_mt_diag.usb_status1,
             last_sample.external, last_sample.charging, last_sample.soc, last_sample.voltage_mv,
             last_sample.current_ma, last_sample.temperature_decic, last_sample.remaining_mah,
             last_sample.full_mah, last_sample.design_mah, last_sample.cycles,
             sample_ok_cnt, sample_err_cnt, yukino_mt6893_i2c_pack(0U), yukino_mt6893_i2c_pack(1U));
}

int yukino_power_open(void)
{
    if (ready)
        return 0;
    DTEntry node;
    const void *val = NULL;
    unsigned len = 0;
    if (SecureDTLookupEntry(NULL, "/yukino-storage", &node) != kSuccess ||
        SecureDTGetProperty(node, "compatible", &val, &len) != kSuccess ||
        len != sizeof("mediatek,mt6893-ufshci") ||
        memcmp(val, "mediatek,mt6893-ufshci", len) != 0) {
        open_stage = 9U;
        return 1;
    }

    open_stage = 1U;
    if (yukino_i2c_open(0U, 0x11015000ULL, 0x11008000ULL, 0U, 204U, 205U, 1U, &gauge_bus) != 0)
        return -1;
    open_stage = 2U;
    struct lk_battery_sample s = {0};
    if (lk_bq28z610_sample(&gauge_bus, 0x55U, &s) != 0)
        return -1;

    open_stage = 3U;
    unsigned mt_id = 0;
    charger_ok = (yukino_i2c_open(1U, 0x11f00000ULL, 0x11f02000ULL, 0U, 202U, 203U, 1U, &charger_bus) == 0 &&
                  lk_mt6360_identify(&charger_bus, 0x34U, &mt_id) == 0) ? 1U : 0U;
    apply_charger(&s);
    last_mt_id = mt_id;
    last_sample = s;
    open_stage = 4U;
    ready = 1U;
    return 0;
}

int yukino_power_sample(struct lk_battery_sample *s)
{
    if (!ready || !s)
        return -1;
    if (lk_bq28z610_sample(&gauge_bus, 0x55U, s) != 0) {
        sample_err_cnt++;
        return -1;
    }
    apply_charger(s);
    last_sample = *s;
    sample_ok_cnt++;
    return 0;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
