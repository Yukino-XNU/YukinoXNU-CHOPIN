#include <platform/watchdog.h>

/* MT6893 TOPRGU watchdog, read/kick only.
 *
 * Evidence for every constant is the downstream driver
 * drivers/watchdog/mtk_wdt.c (chopin-r-oss); the inherited state observed on
 * the device (expdb RAM_CONSOLE wdt_status 0x6, LK config MODE 0x7d,
 * LENGTH 0xFFE0) is what the diagnostic build reports.  No register is written
 * unless the caller explicitly asks for a kick.
 */

static lk_u32 reg_read(const struct mt6893_io *io, lk_u64 base, lk_u32 offset)
{
    return io->read32(io->context, base + offset);
}

int mt6893_watchdog_probe(const struct mt6893_io *io, lk_u64 base,
                          struct mt6893_watchdog_state *state)
{
    if (!io || !io->read32 || !state || (base & 3)) return MT6893_WATCHDOG_BAD_ARGUMENT;
    for (lk_u32 i = 0; i < sizeof(*state); ++i) ((unsigned char *)state)[i] = 0;
    lk_u32 mode = reg_read(io, base, MT6893_WDT_MODE);
    lk_u32 length = reg_read(io, base, MT6893_WDT_LENGTH);
    lk_u32 status = reg_read(io, base, MT6893_WDT_STATUS);
    if (mode == 0xFFFFFFFFu || length == 0xFFFFFFFFu || status == 0xFFFFFFFFu)
        return MT6893_WATCHDOG_BUS_ERROR;
    state->mode = mode;
    state->length = length;
    state->status = status;
    state->enabled = (mode & MT6893_WDT_MODE_EN) != 0;
    state->exrst_en = (mode & MT6893_WDT_MODE_EXRST_EN) != 0;
    state->irq_en = (mode & MT6893_WDT_MODE_IRQ_EN) != 0;
    state->auto_start = (mode & MT6893_WDT_MODE_AUTO_START) != 0;
    state->irq_lvl = (mode & MT6893_WDT_MODE_IRQ_LVL) != 0;
    state->dual_en = (mode & MT6893_WDT_MODE_DUAL_EN) != 0;
    /* WDT_LENGTH = (timeout_seconds << 11) | key(0x8).  Read-back may mask the
     * key bits, so only the timeout field is required to be sane. */
    lk_u32 seconds = (length & ~0x7u) >> 11;
    if (seconds > MT6893_WDT_MAX_TIMEOUT_SECONDS)
        return MT6893_WATCHDOG_INVALID_STATE;
    state->timeout_seconds = seconds;
    state->length_key_present = (length & MT6893_WDT_LENGTH_KEY) == MT6893_WDT_LENGTH_KEY;
    return state->enabled ? MT6893_WATCHDOG_OK : MT6893_WATCHDOG_DISABLED;
}

int mt6893_watchdog_kick(const struct mt6893_io *io, lk_u64 base,
                         const struct mt6893_watchdog_state *state)
{
    if (!io || !io->write32 || !state || (base & 3)) return MT6893_WATCHDOG_BAD_ARGUMENT;
    if (!state->enabled) return MT6893_WATCHDOG_DISABLED;
    io->write32(io->context, base + MT6893_WDT_RST, MT6893_WDT_RST_RELOAD);
    return MT6893_WATCHDOG_OK;
}

int mt6893_watchdog_service(const struct mt6893_io *io, lk_u64 base,
                            const struct mt6893_watchdog_state *state,
                            lk_u32 budget)
{
    if (!io || !state) return MT6893_WATCHDOG_BAD_ARGUMENT;
    if (!state->enabled) return MT6893_WATCHDOG_DISABLED;
    if (!budget) return MT6893_WATCHDOG_BUDGET_EXHAUSTED;
    return mt6893_watchdog_kick(io, base, state);
}

/* Time-bounded scheduler: kick at most once per interval, stop after the
 * total budget or the deadline.  It never disables or reprograms the WDT. */
int mt6893_watchdog_service_init(struct mt6893_watchdog_service *service,
                                 const struct mt6893_watchdog_state *state,
                                 lk_u64 frequency, lk_u64 start_ticks)
{
    if (!service || !state || !frequency) return MT6893_WATCHDOG_BAD_ARGUMENT;
    for (lk_u32 i = 0; i < sizeof(*service); ++i) ((unsigned char *)service)[i] = 0;
    service->frequency = frequency;
    service->start_ticks = start_ticks;
    service->last_kick = start_ticks;
    service->active = state->enabled;
    if (state->timeout_seconds) {
        service->interval = frequency * (state->timeout_seconds / 3 ? state->timeout_seconds / 3 : 1);
        service->deadline = start_ticks + frequency * (state->timeout_seconds * 3 > 30 ? 30 : state->timeout_seconds * 3);
    }
    return service->active ? MT6893_WATCHDOG_OK : MT6893_WATCHDOG_DISABLED;
}

int mt6893_watchdog_service_tick(const struct mt6893_io *io, lk_u64 base,
                                 struct mt6893_watchdog_service *service,
                                 lk_u64 now_ticks)
{
    if (!io || !service) return MT6893_WATCHDOG_BAD_ARGUMENT;
    if (!service->active) return MT6893_WATCHDOG_DISABLED;
    if (now_ticks >= service->deadline) { service->active = 0; return MT6893_WATCHDOG_BUDGET_EXHAUSTED; }
    if (now_ticks - service->last_kick < service->interval) return MT6893_WATCHDOG_OK;
    int status = mt6893_watchdog_kick(io, base, &(struct mt6893_watchdog_state){.enabled = 1});
    if (status == MT6893_WATCHDOG_OK) { service->last_kick = now_ticks; ++service->kicks; }
    else service->active = 0;
    return status;
}
