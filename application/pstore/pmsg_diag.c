#include <lk/pmsg_diag.h>

/* MTK ramoops pmsg append-only backend.
 *
 * The writer mirrors persistent_ram_write() from chopin-r-oss fs/pstore/
 * ram_core.c: append at the current ring start, wrap within the data area, then
 * publish the new start/size. It deliberately differs in two safety ways:
 *  - it validates the existing DBGC header and never clears the zone;
 *  - it writes a bounded duplicate of each record instead of an unbounded log.
 */

#define LK_PMSG_RAM_SIGNATURE 0x43474244u

static volatile lk_u32 *pmsg_header;
static lk_u32 pmsg_capacity;
static lk_u32 pmsg_sequence;
static lk_u32 pmsg_session;
static char pmsg_build[LK_PMSG_DIAG_BUILD_LEN];

static void pmsg_publish(void)
{
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

lk_u32 lk_pmsg_diag_crc32(const void *data, lk_u32 length)
{
    const unsigned char *p = data;
    lk_u32 crc = 0xFFFFFFFFu;
    for (lk_u32 i = 0; i < length; ++i) {
        crc ^= p[i];
        for (lk_u32 bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void record_crc(struct lk_pmsg_diag_record *record)
{
    record->crc32 = 0;
    record->crc32 = lk_pmsg_diag_crc32(record, sizeof(*record));
}

static int record_plausible(const struct lk_pmsg_diag_record *record)
{
    return record->magic == LK_PMSG_DIAG_MAGIC &&
           record->version == LK_PMSG_DIAG_VERSION &&
           record->payload_length <= LK_PMSG_DIAG_PAYLOAD_MAX;
}

lk_u32 lk_pmsg_diag_sequence(void) { return pmsg_sequence; }
lk_u32 lk_pmsg_diag_session(void) { return pmsg_session; }

int lk_pmsg_diag_bind(volatile void *mapping, lk_u32 zone_size, const char *build_tag, lk_u32 session)
{
    pmsg_header = 0;
    pmsg_capacity = 0;
    pmsg_sequence = 0;
    pmsg_session = 0;
    for (lk_u32 i = 0; i < LK_PMSG_DIAG_BUILD_LEN; ++i) pmsg_build[i] = 0;
    if (!mapping || ((lk_uptr)mapping & 3) || zone_size <= 12 ||
        zone_size > 1024u * 1024u) return -1;
    volatile lk_u32 *header = mapping;
    lk_u32 capacity = zone_size - 12u;
    lk_u32 start = header[1], size = header[2];
    if (header[0] != LK_PMSG_RAM_SIGNATURE) return -2;
    if (start >= capacity) return -4;
    if (size > capacity) return -5;
    /* The zone must be large enough for a redundant pair; a one-copy-only zone
     * is refused rather than silently losing the redundancy contract. */
    if (capacity < 2u * sizeof(struct lk_pmsg_diag_record)) return -3;
    if (build_tag)
        for (lk_u32 i = 0; i < LK_PMSG_DIAG_BUILD_LEN && build_tag[i]; ++i)
            pmsg_build[i] = build_tag[i];
    /* Resume the sequence after any plausible records already in the ring
     * (Android may have written raw pmsg bytes; only our magic is counted). */
    volatile unsigned char *data = (volatile unsigned char *)(header + 3);
    for (lk_u32 at = 0; at + sizeof(struct lk_pmsg_diag_record) <= capacity; ++at) {
        if (data[at] != (unsigned char)(LK_PMSG_DIAG_MAGIC & 0xFF) ||
            data[at + 1] != (unsigned char)((LK_PMSG_DIAG_MAGIC >> 8) & 0xFF) ||
            data[at + 2] != (unsigned char)((LK_PMSG_DIAG_MAGIC >> 16) & 0xFF) ||
            data[at + 3] != (unsigned char)((LK_PMSG_DIAG_MAGIC >> 24) & 0xFF)) continue;
        struct lk_pmsg_diag_record record;
        for (lk_u32 i = 0; i < sizeof(record); ++i) ((unsigned char *)&record)[i] = data[at + i];
        if (!record_plausible(&record)) continue;
        if (record.sequence >= pmsg_sequence) pmsg_sequence = record.sequence + 1u;
    }
    pmsg_header = header;
    pmsg_capacity = capacity;
    pmsg_session = session;
    return 0;
}

void lk_pmsg_diag_unbind(void)
{
    pmsg_header = 0;
    pmsg_capacity = 0;
    pmsg_sequence = 0;
}

static int ring_append(const void *source, lk_u32 length)
{
    volatile lk_u32 *header = pmsg_header;
    if (!header || !pmsg_capacity || length == 0 || length > pmsg_capacity) return -1;
    volatile unsigned char *data = (volatile unsigned char *)(header + 3);
    lk_u32 start = header[1], size = header[2];
    if (start >= pmsg_capacity || size > pmsg_capacity) return -1;
    /* A data abort must not make the exception handler retry this mapping. */
    const unsigned char *src = source;
    lk_u32 at = start;
    for (lk_u32 i = 0; i < length; ++i) {
        data[at] = src[i];
        if (++at == pmsg_capacity) at = 0;
    }
    pmsg_publish();
    /* Mirror persistent_ram_write: grow size first (capped), then advance start. */
    lk_u32 new_size = size + length > pmsg_capacity ? pmsg_capacity : size + length;
    lk_u32 new_start = start + length;
    if (new_start >= pmsg_capacity) new_start -= pmsg_capacity * (new_start / pmsg_capacity);
    header[2] = new_size;
    header[1] = new_start;
    pmsg_publish();
    return 0;
}

int lk_pmsg_diag_ready(void)
{
#ifdef LK_CHOPIN_QEMU_PMSG_READY_FAIL
    return 0;
#endif
    return pmsg_header != 0 && pmsg_capacity != 0;
}

int lk_pmsg_diag_emit_verified(unsigned char stage, lk_u64 ticks,
                               const void *payload, unsigned char payload_length)
{
    if (!lk_pmsg_diag_ready()) return -1;
    lk_u32 sequence = pmsg_sequence;
    int status = lk_pmsg_diag_emit(stage, ticks, payload, payload_length);
    if (status) return status;
    pmsg_publish();
    /* Read the ring back and require one CRC-valid record with the exact
     * sequence/stage/session/build.  This confirms the submission, not the
     * durability of the whole zone. */
    volatile unsigned char *data = (volatile unsigned char *)(pmsg_header + 3);
    for (lk_u32 at = 0; at + sizeof(struct lk_pmsg_diag_record) <= pmsg_capacity; ++at) {
        struct lk_pmsg_diag_record record;
        for (lk_u32 i = 0; i < sizeof(record); ++i) ((unsigned char *)&record)[i] = data[at + i];
        if (!record_plausible(&record) || record.sequence != sequence ||
            record.stage != stage || record.session != pmsg_session) continue;
        lk_u32 stored = record.crc32;
        record.crc32 = 0;
        if (lk_pmsg_diag_crc32(&record, sizeof(record)) != stored) continue;
        for (lk_u32 i = 0; i < LK_PMSG_DIAG_BUILD_LEN && i < sizeof(record.build); ++i)
            if ((unsigned char)record.build[i] != (unsigned char)pmsg_build[i]) goto next;
        return 0;
next:
        continue;
    }
    return -4;
}

int lk_pmsg_diag_emit(unsigned char stage, lk_u64 ticks, const void *payload, unsigned char payload_length)
{
    if (!pmsg_header || payload_length > LK_PMSG_DIAG_PAYLOAD_MAX ||
        (payload_length && !payload)) return -1;
    struct lk_pmsg_diag_record record;
    for (lk_u32 i = 0; i < sizeof(record); ++i) ((unsigned char *)&record)[i] = 0;
    record.magic = LK_PMSG_DIAG_MAGIC;
    record.version = LK_PMSG_DIAG_VERSION;
    record.stage = stage;
    record.flags = 0;
    record.payload_length = payload_length;
    record.sequence = pmsg_sequence;
    record.session = pmsg_session;
    record.ticks = ticks;
    for (lk_u32 i = 0; i < LK_PMSG_DIAG_BUILD_LEN; ++i) record.build[i] = pmsg_build[i];
    if (payload_length)
        for (lk_u32 i = 0; i < payload_length; ++i) record.payload[i] = ((const unsigned char *)payload)[i];
    /* Primary copy. */
    record.flags = 0;
    record_crc(&record);
    if (ring_append(&record, sizeof(record))) return -2;
    /* Limited redundant copy with the same sequence; parser dedupes. */
    record.flags = LK_PMSG_DIAG_FLAG_COPY;
    record_crc(&record);
    if (ring_append(&record, sizeof(record))) return -3;
    ++pmsg_sequence;
    return 0;
}

int lk_pmsg_diag_emit_watchdog(unsigned char kind, lk_u64 ticks, unsigned char kicks,
                               unsigned char stop_reason, lk_u32 interval_ticks,
                               lk_u32 deadline_ticks, lk_u32 last_kick_ticks,
                               lk_u32 wdt_mode, lk_u32 wdt_length,
                               lk_u32 wdt_status, lk_u32 now_ticks)
{
    struct lk_pmsg_wdt_payload payload = {
        .kind = kind, .kicks = kicks, .stop_reason = stop_reason, .flags = 0,
        .interval_ticks = interval_ticks, .deadline_ticks = deadline_ticks,
        .last_kick_ticks = last_kick_ticks, .wdt_mode = wdt_mode,
        .wdt_length = wdt_length, .wdt_status = wdt_status, .now_ticks = now_ticks,
    };
    return lk_pmsg_diag_emit(LK_PMSG_STAGE_WATCHDOG, ticks, &payload, sizeof(payload));
}
