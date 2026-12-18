/* Host tests for the M20 minimal, default-off watchdog renewal engine. */
#include <platform/wdt_renew.h>
#include <stdio.h>
#include <string.h>

static unsigned passes, failures;
static void verdict(const char *name, int ok)
{
    if (ok) { ++passes; printf("PASS  %s\n", name); }
    else { ++failures; printf("FAIL  %s\n", name); }
}

struct sim {
    lk_u32 mode, length, status;
    lk_u32 reads, writes, last_value;
    lk_u64 last_addr;
    int read_fail, write_fail, allones;
};
static int sim_read(void *ctx, lk_u64 address, lk_u32 *value)
{
    struct sim *s = ctx;
    ++s->reads;
    if (s->read_fail) return -2;
    if (s->allones) { *value = 0xFFFFFFFFu; return 0; }
    switch ((lk_u32)(address - LK_WDT_RENEW_BASE)) {
        case LK_WDT_RENEW_MODE: *value = s->mode; break;
        case LK_WDT_RENEW_LENGTH: *value = s->length; break;
        case LK_WDT_RENEW_STATUS: *value = s->status; break;
        default: *value = 0xFFFFFFFFu; break;
    }
    return 0;
}
static int sim_write(void *ctx, lk_u64 address, lk_u32 value)
{
    struct sim *s = ctx;
    ++s->writes; s->last_addr = address; s->last_value = value;
    return s->write_fail ? -3 : 0;
}

int main(void)
{
    struct sim s = {0};
    struct lk_wdt_renew_io io = {.context = &s, .read32 = sim_read, .write32 = sim_write};
    struct lk_wdt_renew r;
    const lk_u64 hz = 13000000ull;

    memset(&s, 0, sizeof(s));
    s.mode = 0x7D; s.length = 0xF000; s.status = 0;
    int rc = lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 1000, 10, 8, 90);
    verdict("init default OFF", rc == 0 && r.state == LK_WDT_RENEW_OFF);
    verdict("init performs no MMIO", s.reads == 0 && s.writes == 0);
    rc = lk_wdt_renew_tick(&r, 1000);
    verdict("tick while OFF performs no MMIO", rc == LK_WDT_RENEW_ERR_STATE && s.reads == 0 && s.writes == 0);
    rc = lk_wdt_renew_arm(&r, 1000);
    verdict("arm reads mode/length/status", rc == 0 && s.reads == 3 && s.writes == 0);
    verdict("arm state ACTIVE", r.state == LK_WDT_RENEW_ACTIVE);
    verdict("timeout from LENGTH 0xF000 = 30 s", r.timeout_s == 30);
    verdict("arm never writes", s.writes == 0);

    rc = lk_wdt_renew_tick(&r, 1000 + 9 * hz);
    verdict("idle before interval", rc == LK_WDT_RENEW_IDLE && s.writes == 0);
    rc = lk_wdt_renew_tick(&r, 1000 + 10 * hz);
    verdict("kick at interval", rc == LK_WDT_RENEW_KICKED && s.writes == 1);
    verdict("kick writes only RST reload", s.last_addr == LK_WDT_RENEW_BASE + LK_WDT_RENEW_RST && s.last_value == LK_WDT_RENEW_RST_RELOAD);
    verdict("kick count 1", r.kicks == 1);

    rc = lk_wdt_renew_tick(&r, 1000 + 20 * hz);
    verdict("second kick at next interval", rc == LK_WDT_RENEW_KICKED && s.writes == 2 && r.kicks == 2);

    /* Budget end: no write, stopped, permanently no further kicks. */
    lk_u64 deadline = r.deadline;
    rc = lk_wdt_renew_tick(&r, deadline);
    verdict("deadline exits with BUDGET_END", rc == LK_WDT_RENEW_BUDGET_END && r.state == LK_WDT_RENEW_STOPPED);
    lk_u32 w = s.writes;
    rc = lk_wdt_renew_tick(&r, deadline + 100 * hz);
    verdict("no kick after budget end", rc == LK_WDT_RENEW_ERR_STATE && s.writes == w);

    /* Max-kick bound: 2 kicks only, then stopped even before deadline. */
    memset(&s, 0, sizeof(s)); s.mode = 0x7D; s.length = 0xF000;
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 1, 2, 90);
    lk_wdt_renew_arm(&r, 0);
    lk_wdt_renew_tick(&r, hz);
    lk_wdt_renew_tick(&r, 2 * hz);
    rc = lk_wdt_renew_tick(&r, 3 * hz);
    verdict("max kick bound stops engine", rc == LK_WDT_RENEW_ERR_STATE && s.writes == 2 && r.state == LK_WDT_RENEW_STOPPED);

    /* Disabled mode refuses, no writes. */
    memset(&s, 0, sizeof(s)); s.mode = 0; s.length = 0xF000;
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 90);
    rc = lk_wdt_renew_arm(&r, 0);
    verdict("disabled mode refused", rc == LK_WDT_RENEW_ERR_CONFIG && r.state == LK_WDT_RENEW_REFUSED && s.writes == 0);

    /* Read failure / Data Abort style refusal. */
    memset(&s, 0, sizeof(s)); s.mode = 0x7D; s.length = 0xF000; s.read_fail = 1;
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 90);
    rc = lk_wdt_renew_arm(&r, 0);
    verdict("read failure refuses", rc == LK_WDT_RENEW_ERR_READ && r.state == LK_WDT_RENEW_REFUSED && s.writes == 0);

    /* All-ones bus refusal. */
    memset(&s, 0, sizeof(s)); s.allones = 1;
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 90);
    rc = lk_wdt_renew_arm(&r, 0);
    verdict("all-ones registers refused", rc == LK_WDT_RENEW_ERR_CONFIG && r.state == LK_WDT_RENEW_REFUSED && s.writes == 0);

    /* Wrong address / alignment / bounds refused at init, no MMIO. */
    memset(&s, 0, sizeof(s));
    rc = lk_wdt_renew_init(&r, &io, 0x10006000, hz, 0, 10, 8, 90);
    verdict("wrong base refused", rc == LK_WDT_RENEW_ERR_CONFIG && s.reads == 0 && s.writes == 0);
    rc = lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE + 2, hz, 0, 10, 8, 90);
    verdict("unaligned base refused", rc == LK_WDT_RENEW_ERR_CONFIG);
    rc = lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, 0, 0, 10, 8, 90);
    verdict("zero frequency refused", rc == LK_WDT_RENEW_ERR_CONFIG);
    rc = lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 0, 8, 90);
    verdict("zero interval refused", rc == LK_WDT_RENEW_ERR_CONFIG);
    rc = lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 0, 90);
    verdict("zero max kicks refused", rc == LK_WDT_RENEW_ERR_CONFIG);
    rc = lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 91);
    verdict("budget above 90 s refused", rc == LK_WDT_RENEW_ERR_CONFIG);

    /* Abnormal timeout: LENGTH timeout field zero. */
    memset(&s, 0, sizeof(s)); s.mode = 0x7D; s.length = 0x0000;
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 90);
    rc = lk_wdt_renew_arm(&r, 0);
    verdict("zero timeout refused", rc == LK_WDT_RENEW_ERR_CONFIG && s.writes == 0);

    /* Interval longer than timeout. */
    memset(&s, 0, sizeof(s)); s.mode = 0x7D; s.length = (5u << 11);
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 90);
    rc = lk_wdt_renew_arm(&r, 0);
    verdict("interval > timeout refused", rc == LK_WDT_RENEW_ERR_CONFIG && s.writes == 0);

    /* Write failure: fault, no further retry/write. */
    memset(&s, 0, sizeof(s)); s.mode = 0x7D; s.length = 0xF000; s.write_fail = 1;
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 10, 8, 90);
    lk_wdt_renew_arm(&r, 0);
    rc = lk_wdt_renew_tick(&r, 10 * hz);
    verdict("write failure enters FAULT", rc == LK_WDT_RENEW_ERR_WRITE && r.state == LK_WDT_RENEW_FAULT && s.writes == 1);
    rc = lk_wdt_renew_tick(&r, 20 * hz);
    verdict("no retry after fault", rc == LK_WDT_RENEW_ERR_STATE && s.writes == 1);

    /* The module never writes MODE/LENGTH: all recorded writes are RST 0x1971. */
    memset(&s, 0, sizeof(s)); s.mode = 0x7D; s.length = 0xF000;
    lk_wdt_renew_init(&r, &io, LK_WDT_RENEW_BASE, hz, 0, 1, 4, 10);
    lk_wdt_renew_arm(&r, 0);
    for (int i = 1; i <= 4; ++i) lk_wdt_renew_tick(&r, (lk_u64)i * hz);
    verdict("only RST writes occurred", s.writes == 4 && s.last_addr == LK_WDT_RENEW_BASE + LK_WDT_RENEW_RST && s.last_value == LK_WDT_RENEW_RST_RELOAD);

    printf("SUMMARY pass=%u fail=%u\n", passes, failures);
    return failures ? 1 : 0;
}
