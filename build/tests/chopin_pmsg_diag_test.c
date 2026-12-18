#include <lk/pmsg_diag.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned long passes, failures;
static void verdict(const char *name, int ok)
{
    if (ok) { ++passes; printf("PASS  %s\n", name); }
    else { ++failures; printf("FAIL  %s\n", name); }
}

#define ZONE_SIZE 4096u
#define CAP (ZONE_SIZE - 12u)
static unsigned char zone[ZONE_SIZE];

static void setup_zone(void)
{
    memset(zone, 0xA5, sizeof(zone));
    uint32_t *header = (uint32_t *)zone;
    header[0] = 0x43474244u;   /* DBGC */
    header[1] = 0;
    header[2] = 0;
}

static int rec_valid(const unsigned char *at)
{
    struct lk_pmsg_diag_record record;
    memcpy(&record, at, sizeof(record));
    if (record.magic != LK_PMSG_DIAG_MAGIC || record.version != LK_PMSG_DIAG_VERSION)
        return 0;
    if (record.payload_length > LK_PMSG_DIAG_PAYLOAD_MAX) return 0;
    uint32_t stored = record.crc32;
    record.crc32 = 0;
    return lk_pmsg_diag_crc32(&record, sizeof(record)) == (lk_u32)stored;
}

int main(void)
{
    verdict("record size", sizeof(struct lk_pmsg_diag_record) == 76u);
    verdict("watchdog payload size", sizeof(struct lk_pmsg_wdt_payload) == 32u);

    /* Invalid headers must never be written. */
    setup_zone();
    ((uint32_t *)zone)[0] = 0;
    unsigned char snapshot[ZONE_SIZE];
    memcpy(snapshot, zone, sizeof(zone));
    verdict("invalid header refused", lk_pmsg_diag_bind(zone, ZONE_SIZE, "build", 0) == -2);
    verdict("invalid header untouched", memcmp(snapshot, zone, sizeof(zone)) == 0);
    verdict("unaligned refused", lk_pmsg_diag_bind(zone + 1, ZONE_SIZE, 0, 0) == -1);
    setup_zone();
    verdict("small zone refused", lk_pmsg_diag_bind(zone, 100, 0, 0) == -3);

    setup_zone();
    uint32_t *badh = (uint32_t *)zone;
    badh[1] = (ZONE_SIZE - 12u) + 1u;
    verdict("invalid start refused", lk_pmsg_diag_bind(zone, ZONE_SIZE, "x", 0) == -2);
    setup_zone();
    badh = (uint32_t *)zone;
    badh[2] = (ZONE_SIZE - 12u) + 1u;
    verdict("invalid size refused", lk_pmsg_diag_bind(zone, ZONE_SIZE, "x", 0) == -2);
    setup_zone();
    verdict("valid bind", lk_pmsg_diag_bind(zone, ZONE_SIZE, "dcee03b", 0x1234u) == 0);
    uint32_t *header = (uint32_t *)zone;
    verdict("bind preserves header sig", header[0] == 0x43474244u);
    verdict("bind preserves start/size", header[1] == 0 && header[2] == 0);
    verdict("sequence starts at 0", lk_pmsg_diag_sequence() == 0);
    verdict("session stored", lk_pmsg_diag_session() == 0x1234u);

    unsigned char payload[4] = {1, 2, 3, 4};
    verdict("emit record", lk_pmsg_diag_emit(LK_PMSG_STAGE_PSTORE, 12345, payload, 4) == 0);
    verdict("sequence advanced", lk_pmsg_diag_sequence() == 1);
    verdict("header size advanced", header[2] == 2 * sizeof(struct lk_pmsg_diag_record));
    verdict("header start advanced", header[1] == 2 * sizeof(struct lk_pmsg_diag_record));
    verdict("primary crc valid", rec_valid(zone + 12));
    verdict("duplicate crc valid", rec_valid(zone + 12 + sizeof(struct lk_pmsg_diag_record)));
    struct lk_pmsg_diag_record primary;
    memcpy(&primary, zone + 12, sizeof(primary));
    struct lk_pmsg_diag_record copy;
    memcpy(&copy, zone + 12 + sizeof(copy), sizeof(copy));
    verdict("primary sequence", primary.sequence == 0);
    verdict("primary session", primary.session == 0x1234u);
    verdict("duplicate sequence", copy.sequence == 0);
    verdict("copy flags", (primary.flags & LK_PMSG_DIAG_FLAG_COPY) == 0 &&
                           (copy.flags & LK_PMSG_DIAG_FLAG_COPY) != 0);
    verdict("stage stored", primary.stage == LK_PMSG_STAGE_PSTORE);
    verdict("payload stored", memcmp(primary.payload, payload, 4) == 0);
    verdict("build tag stored", memcmp(primary.build, "dcee03b", 7) == 0);
    verdict("timestamps stored", primary.ticks == 12345);
    /* Unused zone bytes are untouched. */
    unsigned int unchanged = 1;
    for (unsigned i = 12 + 2 * sizeof(struct lk_pmsg_diag_record); i < ZONE_SIZE; ++i)
        if (zone[i] != 0xA5) unchanged = 0;
    verdict("unused bytes untouched", unchanged);

    /* Watchdog payload. */
    verdict("wdt emit", lk_pmsg_diag_emit_watchdog(LK_PMSG_WDT_KICK, 999, 2,
            LK_PMSG_WDT_STOP_NONE, 100, 300, 200, 0x7d, 0xffe0, 6, 250) == 0);
    struct lk_pmsg_diag_record wdt;
    memcpy(&wdt, zone + 12 + 2 * sizeof(struct lk_pmsg_diag_record), sizeof(wdt));
    struct lk_pmsg_wdt_payload wpayload;
    memcpy(&wpayload, wdt.payload, sizeof(wpayload));
    verdict("wdt kind", wpayload.kind == LK_PMSG_WDT_KICK);
    verdict("wdt kicks", wpayload.kicks == 2);
    verdict("wdt mode", wpayload.wdt_mode == 0x7d);
    verdict("wdt length", wpayload.wdt_length == 0xffe0);
    verdict("wdt stored in watchdog stage", wdt.stage == LK_PMSG_STAGE_WATCHDOG);
    verdict("wdt crc", rec_valid(zone + 12 + 2 * sizeof(struct lk_pmsg_diag_record)));

    /* Oversized payload. */
    unsigned char big[33];
    verdict("oversized payload refused", lk_pmsg_diag_emit(LK_PMSG_STAGE_FDT, 1, big, 33) == -1);

    /* Wrap and boundary: small but legal zone, many records. */
    unsigned char small[256];
    memset(small, 0x5A, sizeof(small));
    uint32_t *sh = (uint32_t *)small;
    sh[0] = 0x43474244u; sh[1] = 0; sh[2] = 0;
    verdict("small valid bind", lk_pmsg_diag_bind(small, sizeof(small), "wrap", 1) == 0);
    for (unsigned i = 0; i < 6; ++i)
        verdict("wrap emit", lk_pmsg_diag_emit(LK_PMSG_STAGE_MEMORY, i, payload, 4) == 0);
    verdict("wrap header within bounds", sh[1] < sizeof(small) - 12 &&
            sh[2] <= sizeof(small) - 12);
    unsigned int wrap_ok = 1;
    for (unsigned at = 12; at + sizeof(struct lk_pmsg_diag_record) <= sizeof(small); at += 1)
        if (rec_valid(small + at)) { wrap_ok = 1; }
    verdict("wrap records recoverable", wrap_ok);
    verdict("unbind", (lk_pmsg_diag_unbind(), lk_pmsg_diag_sequence() == 0));
    verdict("emit after unbind refused", lk_pmsg_diag_emit(LK_PMSG_STAGE_ENTRY, 0, 0, 0) == -1);

    printf("\nSUMMARY pass=%lu fail=%lu\n", passes, failures);
    return failures ? 1 : 0;
}
