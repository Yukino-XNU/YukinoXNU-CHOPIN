/* Host regression for the diagnostic log ordering:
 * entry record -> RAM ring -> (after pstore bind) persistent console,
 * with UART gated until pstore is ready. */
#include <lk/log.h>
#include <lk/pstore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long passes, failures;
static void verdict(const char *name, int ok, const char *detail)
{
    if (ok) { ++passes; printf("PASS  %s\n", name); }
    else { ++failures; printf("FAIL  %s   %s\n", name, detail ? detail : ""); }
}

/* platform puts stub: counts how many times the platform sink is asked to run. */
static unsigned long platform_puts_calls;
void lk_platform_puts(const char *text) { (void)text; ++platform_puts_calls; }

int main(void)
{
    const lk_u32 zone_size = 0x10000;
    unsigned char *zone = calloc(1, zone_size);
    verdict("mock zone allocated", zone != 0, "calloc");
    if (!zone) return 1;

    lk_log_init();
    verdict("pstore not ready after log init", !lk_log_persist_ready(), "ready too early");

    /* Entry-style record must land in the RAM ring without any MMIO. */
    lk_log_write("C\n");
    lk_log_write("entry: stage=3(before-main) EL=1\n");
    lk_log_write("build: test-tag\n");
    verdict("no platform output before pstore is ready", platform_puts_calls == 0,
            "platform sink called early");

    verdict("prepare empty zone", !lk_pstore_console_prepare_empty(zone, zone_size), "prepare");
    verdict("attach replays the RAM ring", !lk_log_persist_attach(zone, zone_size), "attach");
    verdict("pstore ready after successful attach", lk_log_persist_ready(), "not ready");
    verdict("ring content persisted", strstr((const char *)zone + 12, "build: test-tag") != 0,
            "marker missing from the console zone");
    unsigned start, size;
    memcpy(&start, zone + 4, 4);
    memcpy(&size, zone + 8, 4);
    verdict("header tracks the replayed length", size > 0 && start == size,
            "unexpected header");

    /* After bind, normal logging still works and appends. */
    unsigned before = size;
    lk_log_write("after-bind line\n");
    memcpy(&size, zone + 8, 4);
    verdict("post-bind writes append", size == before + strlen("after-bind line\n"),
            "size did not grow");

    /* Detach resets readiness. */
    verdict("detach succeeds", !lk_log_persist_attach(0, 0), "detach failed");
    verdict("pstore not ready after detach", !lk_log_persist_ready(), "still ready");

    /* Invalid zone: attach must fail and clear readiness. */
    memset(zone, 0, zone_size);
    zone[0] = 0x78; zone[1] = 0x56; zone[2] = 0x34; zone[3] = 0x12;
    verdict("invalid zone refused", lk_log_persist_attach(zone, zone_size) < 0, "accepted");
    verdict("readiness cleared after failed attach", !lk_log_persist_ready(), "still ready");

    free(zone);
    printf("\nSUMMARY pass=%lu fail=%lu\n", passes, failures);
    return failures ? 1 : 0;
}
