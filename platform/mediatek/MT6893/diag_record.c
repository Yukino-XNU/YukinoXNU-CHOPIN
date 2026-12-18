#include <platform/mt6893_diag.h>

/* Pure formatting of the entry record: no MMIO, no globals, host-testable. */
static void put_char(char *out, lk_u32 capacity, lk_u32 *at, char ch)
{
    if (*at + 1 < capacity) out[(*at)++] = ch;
}

static void put_text(char *out, lk_u32 capacity, lk_u32 *at, const char *text)
{
    while (*text) put_char(out, capacity, at, *text++);
}

static void put_hex64(char *out, lk_u32 capacity, lk_u32 *at, lk_u64 value)
{
    static const char digits[] = "0123456789abcdef";
    for (lk_u32 index = 0; index < 16; ++index)
        put_char(out, capacity, at, digits[(value >> ((15 - index) * 4)) & 0xF]);
}

static void put_el(char *out, lk_u32 capacity, lk_u32 *at, lk_u64 current_el)
{
    lk_u32 el = (lk_u32)((current_el >> 2) & 0x3);
    put_char(out, capacity, at, (char)('0' + el));
}

void mt6893_diag_format_entry(char *out, lk_u32 capacity,
                              const struct mt6893_entry_record *record)
{
    if (!out || capacity < 2) return;
    lk_u32 at = 0;
    if (!record) {
        put_text(out, capacity, &at, "entry record missing");
        out[at] = 0;
        return;
    }
    if (record->magic != MT6893_DIAG_MAGIC) {
        put_text(out, capacity, &at, "entry record absent (magic mismatch)");
        out[at] = 0;
        return;
    }
    put_text(out, capacity, &at, "entry: stage=");
    if (record->stage == MT6893_DIAG_STAGE_PASSED) put_text(out, capacity, &at, "2(passed)");
    else if (record->stage == MT6893_DIAG_STAGE_BEFORE_MAIN) put_text(out, capacity, &at, "3(before-main)");
    else if (record->stage == MT6893_DIAG_STAGE_REJECTED) put_text(out, capacity, &at, "R(rejected)");
    else put_text(out, capacity, &at, "1(entry)");
    put_text(out, capacity, &at, " EL=");
    put_el(out, capacity, &at, record->current_el);
    put_text(out, capacity, &at, " SCTLR=");
    if (record->sctlr == MT6893_DIAG_SCTLR_UNREADABLE) put_text(out, capacity, &at, "n/a");
    else {
        put_text(out, capacity, &at, "0x");
        put_hex64(out, capacity, &at, record->sctlr);
    }
    put_text(out, capacity, &at, "\nx0=0x");
    put_hex64(out, capacity, &at, record->x0);
    put_text(out, capacity, &at, " x1=0x");
    put_hex64(out, capacity, &at, record->x1);
    put_text(out, capacity, &at, " x2=0x");
    put_hex64(out, capacity, &at, record->x2);
    put_text(out, capacity, &at, " x3=0x");
    put_hex64(out, capacity, &at, record->x3);
    put_text(out, capacity, &at, "\n");
    out[at] = 0;
}

void mt6893_diag_set_stage(lk_u32 stage)
{
    if (mt6893_entry_record.magic != MT6893_DIAG_MAGIC) return;
    mt6893_entry_record.stage = stage;
}

/* The record itself: .scratch survives the official BSS clear and is addressed
 * only with ADR (PC-relative) from entry_diag.S. */
struct mt6893_entry_record mt6893_entry_record
    __attribute__((section(".scratch"), aligned(8)));
