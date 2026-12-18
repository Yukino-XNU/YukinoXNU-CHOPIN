/* Host regression for the chopin memory policy.
 *
 * The device's memory planner is feed by a Flat Device Tree only; this test runs
 * it against the checked-in fixture that mirrors the captured live FDT shape,
 * against the real captured live.dtb when one is supplied as argv[1], and
 * against mutated inputs that must be refused.
 *
 * Usage: chopin_memory_map_test [real-live.dtb]
 */
#include <lk/device.h>
#include <lk/memory.h>
#include <stdio.h>
#include <stdlib.h>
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
        free(data);
        fclose(file);
        return 0;
    }
    fclose(file);
    *size = (size_t)length;
    return data;
}

static int contains(const struct lk_memory_map *map, unsigned long long base,
                    unsigned long long size)
{
    struct lk_memory_range want = {base, size};
    for (unsigned i = 0; i < map->reserved_count; ++i)
        if (lk_memory_range_contains(&map->reserved[i], &want)) return 1;
    return 0;
}

static int usable_contains(const struct lk_memory_map *map, unsigned long long base,
                           unsigned long long size)
{
    struct lk_memory_range want = {base, size};
    for (unsigned i = 0; i < map->usable_count; ++i)
        if (lk_memory_range_contains(&map->usable[i], &want)) return 1;
    return 0;
}

static int discover(const unsigned char *data, size_t size, const struct lk_memory_range *extra,
                    unsigned extra_count, struct lk_memory_map *map)
{
    struct lk_fdt tree;
    if (lk_fdt_open(data, size, &tree)) return -100;
    return lk_device_memory_discover(&tree, extra, extra_count, map);
}

int main(int argc, char **argv)
{
    size_t size = 0;
    unsigned char *fixture = load("build/tests/fixtures/chopin-memory.dtb", &size);
    check("fixture fixture loads", fixture && size > 64, "build/tests/fixtures/chopin-memory.dtb");
    if (!fixture) return 1;

    struct lk_memory_map map;
    int status = discover(fixture, size, 0, 0, &map);
    check("fixture plan accepted", status == 0, "lk_device_memory_discover rejected it");
    check("one memory bank", map.bank_count == 1, "expected exactly one bank");
    check("bank base is 0x40000000", map.banks[0].base == 0x40000000ULL, "wrong bank base");
    check("bank size is 8 GiB", map.banks[0].size == 0x200000000ULL, "wrong bank size");
    check("ramoops carveout reserved", contains(&map, 0x48090000ULL, 0xE0000ULL), "missing ramoops");
    check("framebuffer carveout reserved", contains(&map, 0x77A20000ULL, 0x27E0000ULL),
          "missing framebuffer");
    check("allocation stub counted as dynamic", map.dynamic_count == 1, "expected 1 dynamic entry");
    check("carveouts excluded from usable RAM",
          !usable_contains(&map, 0x48090000ULL, 0xE0000ULL) &&
          !usable_contains(&map, 0x77A20000ULL, 0x27E0000ULL), "carveout appears usable");
    check("usable RAM smaller than total RAM", map.total_usable < map.total_ram,
          "no carveout was subtracted");
    unsigned long long baseline_usable = map.total_usable;

    /* An extra range handed over by the loader (image, FDT, ...) must become
     * reserved and shrink the usable total. */
    struct lk_memory_range extra = {0x40000000ULL, 0x1000000ULL};
    struct lk_memory_map with_extra;
    status = discover(fixture, size, &extra, 1, &with_extra);
    check("extra range accepted", status == 0, "suspect extra range was refused");
    check("extra range reserved", contains(&with_extra, 0x40000000ULL, 0x1000000ULL), "not reserved");
    check("extra range subtracted from usable", with_extra.total_usable < baseline_usable,
          "usable total did not shrink");

    /* Mutations that must be refused. */
    struct lk_memory_map bad;
    check("truncated FDT refused", discover(fixture, size - 16, 0, 0, &bad) != 0, "accepted");
    unsigned char *copy = malloc(size);
    check("mutation buffer allocated", copy != 0, "malloc");
    if (copy) {
        memcpy(copy, fixture, size);
        copy[0] ^= 0xff;
        check("bad magic refused", discover(copy, size, 0, 0, &bad) != 0, "accepted");
        free(copy);
    }
    check("NULL tree refused", lk_device_memory_discover(0, 0, 0, &bad) != 0, "accepted");

    size_t invalid_size = 0;
    unsigned char *invalid = load("build/tests/fixtures/chopin-memory-invalid.dtb", &invalid_size);
    check("invalid fixture loads", invalid != 0, "build/tests/fixtures/chopin-memory-invalid.dtb");
    if (invalid) {
        check("unbounded carveout refused", discover(invalid, invalid_size, 0, 0, &bad) != 0,
              "accepted a carveout with no physical bound");
        free(invalid);
    }
    free(fixture);

    /* Optional: the real captured live FDT. */
    if (argc > 1) {
        size_t real_size = 0;
        unsigned char *real = load(argv[1], &real_size);
        check("real live.dtb loads", real != 0, argv[1]);
        if (real) {
            struct lk_memory_map real_map;
            status = discover(real, real_size, 0, 0, &real_map);
            check("real live.dtb plan accepted", status == 0, "rejected");
            check("real live.dtb bank base 0x40000000",
                  real_map.bank_count >= 1 && real_map.banks[0].base == 0x40000000ULL, "wrong base");
            check("real live.dtb bank size 8 GiB",
                  real_map.bank_count >= 1 && real_map.banks[0].size == 0x200000000ULL, "wrong size");
            check("real live.dtb has many carveouts", real_map.reserved_count >= 20,
                  "unexpectedly few reserved ranges");
            check("real live.dtb ramoops reserved", contains(&real_map, 0x48090000ULL, 0xE0000ULL),
                  "missing ramoops");
            check("real live.dtb framebuffer carveout reserved",
                  contains(&real_map, 0x77A20000ULL, 0x27E0000ULL), "missing framebuffer");
            printf("  note: real reserved_count=%u dynamic_count=%u total_ram=%llu total_usable=%llu\n",
                   real_map.reserved_count, real_map.dynamic_count,
                   (unsigned long long)real_map.total_ram,
                   (unsigned long long)real_map.total_usable);
            free(real);
        }
    } else {
        printf("SKIP  real live.dtb (no path supplied as argv[1])\n");
    }

    /* Malformed and overflowing memory descriptions must be refused. */
    const char *negative_fixtures[] = {"build/tests/fixtures/chopin-memory-overflow.dtb",
                                       "build/tests/fixtures/chopin-memory-badreg.dtb"};
    for (unsigned index = 0; index < sizeof(negative_fixtures) / sizeof(negative_fixtures[0]);
         ++index) {
        size_t negative_size = 0;
        unsigned char *negative = load(negative_fixtures[index], &negative_size);
        char label[96];
        snprintf(label, sizeof(label), "malformed fixture refused: %s",
                 strrchr(negative_fixtures[index], '/') + 1);
        check(label, negative && discover(negative, negative_size, 0, 0, &bad) != 0, "accepted");
        free(negative);
    }

    printf("\nSUMMARY pass=%lu fail=%lu\n", passes, failures);
    return failures ? 1 : 0;
}
