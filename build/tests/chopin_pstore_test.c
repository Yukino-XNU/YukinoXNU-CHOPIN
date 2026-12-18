/* Host regression for the chopin ramoops console policy and the official
 * persistent_ram console backend (diagnostic build compile flags).
 *
 * Expected windows come from the kernel's own zone layout with its module
 * defaults (record_size = ftrace_size = 4096, ecc = 0), confirmed by the
 * captured /sys/module/ramoops/parameters on the device:
 *   dump = 0xe0000 - 2*0x40000 - 0x1000 - 0x10000 = 0x4f000
 *   console = 0x48090000 + 0x4f000 = 0x480df000 / 0x40000
 */
#include <lk/device.h>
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

static unsigned char *load(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    if (fseek(file, 0, SEEK_END)) { fclose(file); return 0; }
    long length = ftell(file);
    if (length <= 0) { fclose(file); return 0; }
    rewind(file);
    unsigned char *data = malloc((size_t)length);
    if (!data) { fclose(file); return 0; }
    if (fread(data, 1, (size_t)length, file) != (size_t)length) {
        free(data); fclose(file); return 0;
    }
    fclose(file);
    *size = (size_t)length;
    return data;
}

static int console_window(const char *path, struct lk_memory_range *range)
{
    size_t size = 0;
    unsigned char *data = load(path, &size);
    if (!data) return -100;
    struct lk_fdt tree;
    int status = lk_fdt_open(data, size, &tree);
    if (!status) status = lk_device_persistent_console(&tree, range);
    free(data);
    return status;
}

static void expect_window(const char *label, const char *path, lk_u64 base, lk_u64 size)
{
    struct lk_memory_range range = {0, 0};
    int status = console_window(path, &range);
    char detail[160];
    snprintf(detail, sizeof(detail), "status=%d base=0x%llx size=0x%llx",
             status, (unsigned long long)range.base, (unsigned long long)range.size);
    verdict(label, status == 0 && range.base == base && range.size == size, detail);
}

static void expect_refused(const char *label, const char *path)
{
    struct lk_memory_range range = {0, 0};
    int status = console_window(path, &range);
    char detail[120];
    snprintf(detail, sizeof(detail), "accepted: status=%d base=0x%llx", status,
             (unsigned long long)range.base);
    verdict(label, status < 0 && !range.base && !range.size, detail);
}

static void backend_tests(void)
{
    const size_t zone_size = 0x40000;
    unsigned char *zone = malloc(zone_size);
    verdict("backend zone allocated", zone != 0, "malloc");
    if (!zone) return;
    memset(zone, 0, zone_size);
    struct lk_pstore_header header;
    verdict("read header on zero zone",
            !lk_pstore_console_read_header(zone, (lk_u32)zone_size, &header), "read failed");
    verdict("prepare empty zone", !lk_pstore_console_prepare_empty(zone, (lk_u32)zone_size),
            "prepare failed");
    verdict("bind prepared zone", !lk_pstore_console_bind(zone, (lk_u32)zone_size),
            "bind failed");

    const char *text = "YukinoXNU Booted\nentry: stage=3(before-main) EL=1\n";
    lk_pstore_console_write(text);
    unsigned sig, start, used;
    memcpy(&sig, zone + 0, 4);
    memcpy(&start, zone + 4, 4);
    memcpy(&used, zone + 8, 4);
    verdict("signature is DBGC", sig == 0x43474244U, "wrong signature");
    /* Official and kernel convention: start advances with size (this is exactly
     * the header Linux leaves after its own write); vertical clipping is applied
     * when the kernel saves the old log. */
    verdict("start matches size before wrap", start == used, "unexpected start");
    verdict("size tracks the text", used == strlen(text), "wrong size");
    verdict("data begins after the 12-byte header",
            !memcmp(zone + 12, text, strlen(text)), "wrong payload");

    lk_pstore_console_write("second\n");
    memcpy(&used, zone + 8, 4);
    verdict("append grows size", used == strlen(text) + strlen("second\n"), "append failed");

    unsigned char *bad = malloc(zone_size);
    if (bad) {
        memset(bad, 0, zone_size);
        unsigned wrong = 0x12345678;
        memcpy(bad, &wrong, 4);
        verdict("invalid signature refused by bind",
                lk_pstore_console_bind(bad, (lk_u32)zone_size) < 0, "accepted bad signature");
        verdict("prepare_empty refuses nonzero header",
                lk_pstore_console_prepare_empty(bad, (lk_u32)zone_size) < 0, "overwrote header");
        memset(bad, 0, zone_size);
        unsigned oversized = (unsigned)zone_size;
        memcpy(bad + 8, &oversized, 4);
        unsigned good = 0x43474244U;
        memcpy(bad, &good, 4);
        verdict("size beyond capacity refused",
                lk_pstore_console_bind(bad, (lk_u32)zone_size) < 0, "accepted oversized size");
        memset(bad, 0, zone_size);
        memcpy(bad, &good, 4);
        unsigned start_bad = 8, size_ok = 4;
        memcpy(bad + 4, &start_bad, 4);
        memcpy(bad + 8, &size_ok, 4);
        verdict("start beyond size refused",
                lk_pstore_console_bind(bad, (lk_u32)zone_size) < 0, "accepted bad start");
        free(bad);
    }

    memset(zone, 0, zone_size);
    lk_pstore_console_prepare_empty(zone, (lk_u32)zone_size);
    lk_pstore_console_bind(zone, (lk_u32)zone_size);
    char big[1024];
    memset(big, 'A', sizeof(big) - 1);
    big[sizeof(big) - 1] = 0;
    for (unsigned i = 0; i < (zone_size / sizeof(big)) + 2; ++i) lk_pstore_console_write(big);
    memcpy(&used, zone + 8, 4);
    verdict("full zone caps size at capacity", used == zone_size - 12, "size not capped");
    memcpy(&start, zone + 4, 4);
    verdict("full zone resets start to zero", start == 0, "start moved");
    lk_pstore_console_write("after full\n");
    memcpy(&used, zone + 8, 4);
    verdict("write after full is a no-op", used == zone_size - 12, "size changed after full");
    free(zone);
}

int main(int argc, char **argv)
{
    expect_window("default kernel parameters -> 0x480df000",
                  "build/tests/fixtures/chopin-pstore.dtb", 0x480DF000ULL, 0x40000ULL);
    expect_window("explicit ftrace 0x1000 keeps the same window",
                  "build/tests/fixtures/chopin-pstore-ftrace.dtb", 0x480DF000ULL, 0x40000ULL);
    expect_window("ftrace 0x10000 shifts the console to 0x480d0000",
                  "build/tests/fixtures/chopin-pstore-ftrace-large.dtb",
                  0x480D0000ULL, 0x40000ULL);

    static const struct { const char *label, *file; } refused[] = {
        {"ECC enabled refused", "build/tests/fixtures/chopin-pstore-ecc.dtb"},
        {"non-power-of-two record refused",
         "build/tests/fixtures/chopin-pstore-bad-record.dtb"},
        {"mismatched bootargs", "build/tests/fixtures/chopin-pstore-mismatch.dtb"},
        {"missing no-map", "build/tests/fixtures/chopin-pstore-missing-nomap.dtb"},
        {"disabled status", "build/tests/fixtures/chopin-pstore-disabled.dtb"},
        {"duplicate pstore nodes", "build/tests/fixtures/chopin-pstore-duplicate.dtb"},
        {"oversized console", "build/tests/fixtures/chopin-pstore-bad-console.dtb"},
        {"malformed bootargs", "build/tests/fixtures/chopin-pstore-bad-args.dtb"},
    };
    for (unsigned i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
        expect_refused(refused[i].label, refused[i].file);

    if (argc > 1) {
        struct lk_memory_range real = {0, 0};
        int status = console_window(argv[1], &real);
        verdict("captured live FDT yields the console zone",
                !status && real.base == 0x480DF000ULL && real.size == 0x40000ULL,
                "unexpected live-FDT console window");
        printf("  live FDT console: base=0x%llx size=0x%llx status=%d\n",
               (unsigned long long)real.base, (unsigned long long)real.size, status);
    } else {
        printf("SKIP  captured live FDT (pass it as argv[1])\n");
    }

    printf("\n=== persistent_ram backend ===\n");
    backend_tests();

    printf("\nSUMMARY pass=%lu fail=%lu\n", passes, failures);
    return failures ? 1 : 0;
}
