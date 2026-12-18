#include <lk/secure_rng.h>
#include <lk/fdt.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned mode, calls;
int lk_entropy_word(lk_u64 *value) { (void)value; return -2; }
int lk_smccc_smc32(lk_u32 fid, lk_u32 argument, struct lk_smc_result *r)
{
    assert(fid == 0x8200026a && argument == 0x74726e67);
    ++calls;
    if (mode == 8) return -1;
    for (unsigned i = 0; i < 4; ++i) r->a[i] = calls + i;
    if (mode == 1 || (mode == 6 && calls <= 2)) memset(r, 0, sizeof(*r));
    if (mode == 2 || (mode == 7 && calls > 1)) r->a[0] = ~(lk_u64)0;
    if (mode == 3) for (unsigned i = 0; i < 4; ++i) r->a[i] = 7 + i;
    if (mode == 4) for (unsigned i = 0; i < 4; ++i) r->a[i] = calls % 2 + i;
    if (mode == 5) for (unsigned i = 0; i < 4; ++i) r->a[i] |= 0xffffffff00000000ULL;
    return 0;
}
static unsigned char blob[4096];
static const char names[] = "compatible\0methods\0method-fid\0quality\0status\0";
enum { METHOD = sizeof("compatible"), FID = METHOD + sizeof("methods"),
       QUALITY = FID + sizeof("method-fid"), STATUS = QUALITY + sizeof("quality") };
static void be32(unsigned at, unsigned v)
{
    blob[at] = v >> 24; blob[at+1] = v >> 16; blob[at+2] = v >> 8; blob[at+3] = v;
}
static void prop(unsigned *at, unsigned name, const void *v, unsigned size)
{
    be32(*at, 3); be32(*at+4, size); be32(*at+8, name);
    memcpy(blob+*at+12, v, size); *at = (*at+12+size+3)&~3U;
}
static unsigned fixture(unsigned variant)
{
    memset(blob, 0, sizeof(blob)); be32(56, 1);
    unsigned at = 64;
    for (unsigned node = 0; node < (variant == 6 ? 2U : 1U); ++node) {
        be32(at, 1); memcpy(blob+at+4, "hwrng", 6); at += 12;
        const char compatible[] = "vendor,alias\0arm,sec-rng";
        prop(&at, 0, compatible, sizeof(compatible));
        if (variant != 5) prop(&at, METHOD, variant == 1 ? "hvc" : "smc", 4);
        unsigned char fid[4] = {2, 0x6a, 0, 0}, quality[2] = {3, 0x84};
        if (variant == 2) { fid[0] = 0x6a; fid[1] = 2; }
        prop(&at, FID, fid, variant == 3 ? 4 : 2);
        if (variant == 4) prop(&at, FID, fid, 2);
        if (variant == 7) quality[0] = quality[1] = 0;
        prop(&at, QUALITY, quality, 2);
        if (variant == 8) prop(&at, STATUS, "disabled", 9);
        be32(at, 2); at += 4;
    }
    be32(at, 2); be32(at+4, 9); at += 8;
    memcpy(blob+at, names, sizeof(names));
    be32(0, 0xd00dfeed); be32(4, at+sizeof(names)); be32(8, 56); be32(12, at);
    be32(16, 40); be32(20, 17); be32(24, 16); be32(32, sizeof(names)); be32(36, at-56);
    return at + sizeof(names);
}
int main(int argc, char **argv)
{
    struct lk_secure_rng_config cfg = {0x8200026a, 0x74726e67};
    lk_u64 word = 123;
    assert(!lk_secure_rng_configure(NULL)); calls = 0;
    assert(lk_secure_rng_word(&word) == -2 && !word && !calls);
    assert(lk_secure_rng_word(NULL) == -2);
    assert(!lk_secure_rng_configure(&cfg));
    for (mode = 0; mode < 9; ++mode) {
        calls = 0; word = 123;
        int status = lk_secure_rng_word(&word);
        if (mode == 0 || mode == 4 || mode == 5) {
            lk_u64 expected = mode == 4 ? 1ULL << 32 : (2ULL | 3ULL << 32);
            assert(!status && calls == 2 && word == expected);
        } else if (mode == 1 || mode == 6) assert(status == -1 && !word && calls == 1);
        else assert(status == -2 && !word && calls <= 2);
    }
    struct lk_secure_rng_config bad = cfg; bad.argument = 1;
    assert(lk_secure_rng_configure(&bad)); calls = 0;
    assert(lk_secure_rng_word(&word) == -2 && !calls);
    assert(!lk_secure_rng_configure(&cfg));
    struct lk_secure_rng_report r;
    for (mode = 0; mode < 9; ++mode) {
        calls = 0; int status = lk_secure_rng_probe(&cfg, &r);
        if (mode == 0 || mode == 5 || mode == 6) {
            assert(!status && r.stage == 5 && r.bytes == 64 && r.calls == (mode == 6 ? 6U : 4U));
        } else {
            assert(status && r.calls == calls && r.bytes < 64);
            if (mode == 1) assert(r.calls == 32 && r.stage == 3);
            if (mode == 2 || mode == 7) assert(status == -2 && r.error == 0xffffffff);
            if (mode == 3 || mode == 4) assert(status == -3 && r.stage == 4);
            if (mode == 8) assert(status == -2 && r.calls == 1 && !r.error);
        }
    }
    calls = 0; cfg.fid = 0xc200026a;
    assert(lk_secure_rng_probe(&cfg, &r) && !calls && r.stage == 1);
    assert(lk_secure_rng_probe(NULL, &r)); assert(lk_secure_rng_probe(&cfg, NULL));
    for (unsigned v = 0; v < 9; ++v) {
        struct lk_fdt tree; unsigned size = fixture(v);
        assert(!lk_fdt_open(blob, size, &tree));
        int status = lk_platform_secure_rng_config(&tree, &cfg);
        assert((v == 0) == !status);
        if (!status) assert(cfg.fid == 0x8200026a && cfg.argument == 0x74726e67);
        else assert(!cfg.fid && !cfg.argument);
    }
    if (argc == 2) {
        FILE *f = fopen(argv[1], "rb"); assert(f);
        unsigned char *data = malloc(LK_FDT_MAX_SIZE); assert(data);
        size_t size = fread(data, 1, LK_FDT_MAX_SIZE, f); assert(!ferror(f)); fclose(f);
        struct lk_fdt tree; assert(!lk_fdt_open(data, size, &tree));
        assert(!lk_platform_secure_rng_config(&tree, &cfg)); free(data);
        puts("Captured MT6985 FDT secure RNG protocol verified; no hardware calls");
    }
    puts("Secure RNG: bounded retries, errors, repeated samples, SMC32 widths and FDT refusal passed");
}
