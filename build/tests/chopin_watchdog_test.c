/* Host regression for the MT6893 watchdog driver (simulated registers). */
#include <platform/watchdog.h>
#include <stdio.h>
#include <string.h>

static unsigned long passes, failures;
static void verdict(const char *name, int ok)
{
    if (ok) { ++passes; printf("PASS  %s\n", name); }
    else { ++failures; printf("FAIL  %s\n", name); }
}

struct sim { lk_u32 mode, length, status; lk_u32 writes; lk_u32 last_write; lk_u64 last_addr; };
static lk_u32 sim_read(void *context, lk_u64 address)
{
    struct sim *s = context;
    lk_u32 off = (lk_u32)(address - MT6893_TOPRGU_BASE);
    if (off == MT6893_WDT_MODE) return s->mode;
    if (off == MT6893_WDT_LENGTH) return s->length;
    if (off == MT6893_WDT_STATUS) return s->status;
    if (off == MT6893_WDT_RST) return 0;
    return 0xFFFFFFFFu;
}
static void sim_write(void *context, lk_u64 address, lk_u32 value)
{
    struct sim *s = context;
    ++s->writes;
    s->last_addr = address;
    s->last_write = value;
}

int main(void)
{
    struct mt6893_io io = {0};
    struct mt6893_watchdog_state state;
    struct sim s;
    io.context = &s;
    io.read32 = sim_read;
    io.write32 = sim_write;

    /* Inherited device state observed in the stock-LK log: MODE 0x7d,
     * LENGTH 0xFFE0 (timeout field 31 s, key bits masked), STATUS 0x6. */
    memset(&s, 0, sizeof(s));
    s.mode = 0x7d; s.length = 0xFFE0; s.status = 0x6;
    int rc = mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &state);
    verdict("probe enabled state", rc == MT6893_WATCHDOG_OK);
    verdict("mode decoded enabled", state.enabled);
    verdict("timeout decodes to 31 s", state.timeout_seconds == 31);
    verdict("timeout at maximum is accepted", state.timeout_seconds <= MT6893_WDT_MAX_TIMEOUT_SECONDS);
    verdict("length key reported masked", !state.length_key_present);
    verdict("status preserved", state.status == 0x6);
    verdict("probe performs no write", s.writes == 0);

    /* Key present variant: (15 << 11) | 0x8. */
    memset(&s, 0, sizeof(s));
    s.mode = 0x7d; s.length = (15u << 11) | 0x8; s.status = 0;
    rc = mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &state);
    verdict("key-present length accepted", rc == MT6893_WATCHDOG_OK && state.length_key_present);
    verdict("15 s timeout decoded", state.timeout_seconds == 15);

    /* Kick writes only the reload value to WDT_RST. */
    memset(&s, 0, sizeof(s));
    s.mode = 0x7d; s.length = 0xFFE0;
    mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &state);
    rc = mt6893_watchdog_kick(&io, MT6893_TOPRGU_BASE, &state);
    verdict("kick succeeds", rc == MT6893_WATCHDOG_OK);
    verdict("kick writes reload", s.writes == 1 && s.last_write == MT6893_WDT_RST_RELOAD);
    verdict("kick targets WDT_RST", s.last_addr == MT6893_TOPRGU_BASE + MT6893_WDT_RST);

    /* Disabled watchdog: probe reports DISABLED, kick/service never write. */
    memset(&s, 0, sizeof(s));
    s.mode = 0; s.length = 0xFFE0;
    rc = mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &state);
    verdict("disabled probe result", rc == MT6893_WATCHDOG_DISABLED && !state.enabled);
    rc = mt6893_watchdog_kick(&io, MT6893_TOPRGU_BASE, &state);
    verdict("disabled kick refused", rc == MT6893_WATCHDOG_DISABLED && s.writes == 0);
    rc = mt6893_watchdog_service(&io, MT6893_TOPRGU_BASE, &state, 4);
    verdict("disabled service refused", rc == MT6893_WATCHDOG_DISABLED && s.writes == 0);

    /* Bounded service: budget exhausted means no write. */
    memset(&s, 0, sizeof(s));
    s.mode = 0x7d; s.length = 0xFFE0;
    mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &state);
    rc = mt6893_watchdog_service(&io, MT6893_TOPRGU_BASE, &state, 0);
    verdict("zero budget refused", rc == MT6893_WATCHDOG_BUDGET_EXHAUSTED && s.writes == 0);
    rc = mt6893_watchdog_service(&io, MT6893_TOPRGU_BASE, &state, 1);
    verdict("one budget kick", rc == MT6893_WATCHDOG_OK && s.writes == 1);

    /* Bus error: all-ones reads. */
    memset(&s, 0, sizeof(s));
    s.mode = 0xFFFFFFFFu; s.length = 0xFFFFFFFFu; s.status = 0xFFFFFFFFu;
    rc = mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &state);
    verdict("all-ones bus rejected", rc == MT6893_WATCHDOG_BUS_ERROR);
    verdict("bus error performs no write", s.writes == 0);

    /* Invalid timeout encoding (32 s > documented maximum). */
    memset(&s, 0, sizeof(s));
    s.mode = 0x7d; s.length = 32u << 11;
    rc = mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &state);
    verdict("timeout above maximum rejected", rc == MT6893_WATCHDOG_INVALID_STATE);

    /* Bad arguments. */
    rc = mt6893_watchdog_probe(0, MT6893_TOPRGU_BASE, &state);
    verdict("null io rejected", rc == MT6893_WATCHDOG_BAD_ARGUMENT);
    rc = mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE + 1, &state);
    verdict("unaligned base rejected", rc == MT6893_WATCHDOG_BAD_ARGUMENT);

    /* service scheduler: interval, deadline and budget-a-b-c */
    memset(&s, 0, sizeof(s));
    s.mode = 0x7d; s.length = (3u << 11) | 0x8;   /* timeout 3 s */
    mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &state);
    struct mt6893_watchdog_service svc;
    lk_u64 freq = 1000;
    rc = mt6893_watchdog_service_init(&svc, &state, freq, 0);
    verdict("service scheduler init", rc == MT6893_WATCHDOG_OK && svc.active);
    rc = mt6893_watchdog_service_tick(&io, MT6893_TOPRGU_BASE, &svc, 500);
    verdict("service tick before interval does not kick", rc == MT6893_WATCHDOG_OK && s.writes == 0);
    rc = mt6893_watchdog_service_tick(&io, MT6893_TOPRGU_BASE, &svc, 1000);
    verdict("service tick at interval kicks once", rc == MT6893_WATCHDOG_OK && s.writes == 1);
    rc = mt6893_watchdog_service_tick(&io, MT6893_TOPRGU_BASE, &svc, 9000);
    verdict("service stops at deadline (budget exhausted)",
            rc == MT6893_WATCHDOG_BUDGET_EXHAUSTED && s.writes == 1 && !svc.active);
    rc = mt6893_watchdog_service_tick(&io, MT6893_TOPRGU_BASE, &svc, 20000);
    verdict("stopped service never kicks again", rc == MT6893_WATCHDOG_DISABLED && s.writes == 1);

    printf("\nSUMMARY pass=%lu fail=%lu\n", passes, failures);
    return failures ? 1 : 0;
}
