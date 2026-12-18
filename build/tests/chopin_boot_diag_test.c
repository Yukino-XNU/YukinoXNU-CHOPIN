/* Host regression for the M9b-Prep diagnostic logic (pure C, no MMIO). */
#include <platform/mt6893_diag.h>
#include <stdio.h>
#include <string.h>

static unsigned long passes, failures;

static void check(const char *name, int condition, const char *detail)
{
    if (condition) {
        ++passes;
        printf("PASS  %s\n", name);
    } else {
        ++failures;
        printf("FAIL  %s   %s\n", name, detail ? detail : "");
    }
}

static int contains(const char *text, const char *needle)
{
    return strstr(text, needle) != 0;
}

static void format(char *out, size_t capacity, lk_u64 el, lk_u64 sctlr, lk_u32 stage)
{
    struct mt6893_entry_record record;
    memset(&record, 0, sizeof(record));
    record.magic = MT6893_DIAG_MAGIC;
    record.stage = stage;
    record.current_el = el;
    record.sctlr = sctlr;
    record.x0 = 0x47C80000;
    mt6893_diag_format_entry(out, (lk_u32)capacity, &record);
}

int main(void)
{
    char text[384];

    format(text, sizeof(text), 0x4, 0x30C50838, MT6893_DIAG_STAGE_ENTRY);
    printf("%s", text);
    check("EL1 record decoded", contains(text, "EL=1"), "wrong EL");
    check("EL1 SCTLR printed", contains(text, "SCTLR=0x0000000030c50838"), "wrong SCTLR");
    check("stage 1 shown", contains(text, "stage=1(entry)"), "wrong stage");
    check("x0 shown", contains(text, "x0=0x0000000047c80000"), "wrong x0");

    format(text, sizeof(text), 0x8, 0x30C50838, MT6893_DIAG_STAGE_BEFORE_MAIN);
    check("EL2 before-main record decoded",
          contains(text, "EL=2") && contains(text, "stage=3(before-main)"), "wrong EL2 record");

    format(text, sizeof(text), 0xC, MT6893_DIAG_SCTLR_UNREADABLE, MT6893_DIAG_STAGE_REJECTED);
    check("EL3 rejected record shows n/a SCTLR",
          contains(text, "EL=3") && contains(text, "SCTLR=n/a") &&
          contains(text, "stage=R(rejected)"), "wrong EL3 record");

    format(text, sizeof(text), 0x0, MT6893_DIAG_SCTLR_UNREADABLE, MT6893_DIAG_STAGE_REJECTED);
    check("EL0 abnormal record decoded", contains(text, "EL=0"), "wrong EL0 record");

    struct mt6893_entry_record empty;
    memset(&empty, 0, sizeof(empty));
    mt6893_diag_format_entry(text, sizeof(text), &empty);
    check("absent record reported", contains(text, "absent"), "did not report absence");

    char small[10];
    format(small, sizeof(small), 0x4, 0, MT6893_DIAG_STAGE_ENTRY);
    check("formatter truncates safely", strlen(small) < sizeof(small), "overflowed");

    /* UART decision logic: DLAB and dead-window handling. */
    check("lcr: plain 8N1 usable", mt6893_uart_lcr_usable(0x03) == 0, "refused a usable LCR");
    check("lcr: DLAB refused", mt6893_uart_lcr_usable(0x83) == -2, "accepted DLAB");
    check("lcr: no-response refused", mt6893_uart_lcr_usable(0xFFFFFFFFu) == -3, "accepted 0xff");
    check("lsr: THRE state usable", mt6893_uart_lsr_usable(0x60) == 0, "refused a usable LSR");
    check("lsr: no-response refused", mt6893_uart_lsr_usable(0xFFFFFFFFu) == -3, "accepted 0xff");

    printf("\nSUMMARY pass=%lu fail=%lu\n", passes, failures);
    return failures ? 1 : 0;
}
