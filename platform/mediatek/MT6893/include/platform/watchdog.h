#pragma once

#include <platform/mt6893_io.h>

/* MT6893 TOPRGU watchdog driver (source + offline tests only this round).
 *
 * Register semantics are taken from the device's downstream kernel driver
 * (drivers/watchdog/mtk_wdt.c, chopin-r-oss):
 *   WDT_MODE      0x00  EN bit0, EXRST_EN bit2, IRQ_EN bit3, AUTO_START bit4,
 *                       IRQ_LVL bit5, DUAL_EN bit6, key 0x22000000
 *   WDT_LENGTH    0x04  timeout encoding: (timeout_seconds << 11) | 0x8
 *   WDT_RST       0x08  write WDT_RST_RELOAD (0x1971) to kick
 *   WDT_STATUS    0x0c  cleared by a WDT_MODE write; backup lives in NONRST_REG
 *   WDT_SWRST     0x14  software reset (key 0x1209) -- never written here
 * The driver never arms the watchdog and never changes the timeout; it can
 * read the inherited state and, only when the caller explicitly enables
 * service, kick it a bounded number of times.
 */
#define MT6893_WDT_MODE 0x00u
#define MT6893_WDT_LENGTH 0x04u
#define MT6893_WDT_RST 0x08u
#define MT6893_WDT_STATUS 0x0Cu
#define MT6893_WDT_SWRST 0x14u

#define MT6893_WDT_MODE_EN (1u << 0)
#define MT6893_WDT_MODE_EXRST_EN (1u << 2)
#define MT6893_WDT_MODE_IRQ_EN (1u << 3)
#define MT6893_WDT_MODE_AUTO_START (1u << 4)
#define MT6893_WDT_MODE_IRQ_LVL (1u << 5)
#define MT6893_WDT_MODE_DUAL_EN (1u << 6)
#define MT6893_WDT_MODE_KEY 0x22000000u
#define MT6893_WDT_LENGTH_KEY 0x8u
#define MT6893_WDT_RST_RELOAD 0x1971u

#define MT6893_WDT_MAX_TIMEOUT_SECONDS 31u

struct mt6893_watchdog_state {
    lk_u32 mode, length, status;
    int enabled, exrst_en, irq_en, auto_start, irq_lvl, dual_en;
    lk_u32 timeout_seconds;
    int length_key_present;
};

enum mt6893_watchdog_result {
    MT6893_WATCHDOG_OK = 0,
    MT6893_WATCHDOG_DISABLED = 1,
    MT6893_WATCHDOG_BAD_ARGUMENT = -1,
    MT6893_WATCHDOG_BUS_ERROR = -2,
    MT6893_WATCHDOG_INVALID_STATE = -3,
    MT6893_WATCHDOG_BUDGET_EXHAUSTED = -4,
};

/* Read-only decode of the inherited watchdog state.  Returns OK, DISABLED or
 * a negative error; never writes a register. */
int mt6893_watchdog_probe(const struct mt6893_io *io, lk_u64 base,
                          struct mt6893_watchdog_state *state);

/* Kick once.  Refuses when the watchdog is not enabled; the caller must first
 * have probed the state and decided that service is safe. */
int mt6893_watchdog_kick(const struct mt6893_io *io, lk_u64 base,
                         const struct mt6893_watchdog_state *state);

/* Bounded service: kick while `budget` is non-zero, then stop.  This is the
 * only intended mechanism for a wait loop; it never disables the watchdog and
 * never writes WDT_MODE/LENGTH. */
int mt6893_watchdog_service(const struct mt6893_io *io, lk_u64 base,
                            const struct mt6893_watchdog_state *state,
                            lk_u32 budget);

struct mt6893_watchdog_service {
    lk_u64 frequency, start_ticks, last_kick, interval, deadline;
    lk_u32 kicks;
    int active;
};

int mt6893_watchdog_service_init(struct mt6893_watchdog_service *service,
                                 const struct mt6893_watchdog_state *state,
                                 lk_u64 frequency, lk_u64 start_ticks);
int mt6893_watchdog_service_tick(const struct mt6893_io *io, lk_u64 base,
                                 struct mt6893_watchdog_service *service,
                                 lk_u64 now_ticks);
