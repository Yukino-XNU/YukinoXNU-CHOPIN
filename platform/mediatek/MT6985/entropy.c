#include <lk/secure_rng.h>
#include <lk/fdt.h>

struct search {
    const unsigned char *method, *fid, *quality;
    lk_u32 method_size, fid_size, quality_size, seen;
    int match, enabled, bad, found;
};
static int string(const unsigned char *p, lk_u32 size, const char *s)
{
    lk_u32 i = 0;
    while (i < size && s[i] && p[i] == (unsigned char)s[i]) ++i;
    return i + 1 == size && !s[i] && !p[i];
}
static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static int visit(const struct lk_fdt_event *e, void *context)
{
    struct search *s = context;
    if (e->depth != 1) return 0;
    if (e->type == LK_FDT_NODE_BEGIN) {
        int found = s->found;
        *s = (struct search){.enabled = 1, .found = found};
    } else if (e->type == LK_FDT_PROPERTY) {
        lk_u32 bit = 0;
        if (equal(e->name, "compatible")) {
            bit = 1;
            for (lk_u32 at = 0; at < e->size;) {
                lk_u32 end = at;
                while (end < e->size && e->value[end]) ++end;
                if (end == e->size) { s->bad = 1; break; }
                if (string(e->value + at, end - at + 1, "arm,sec-rng")) s->match = 1;
                at = end + 1;
            }
        } else if (equal(e->name, "methods")) {
            bit = 2; s->method = e->value; s->method_size = e->size;
        } else if (equal(e->name, "method-fid")) {
            bit = 4; s->fid = e->value; s->fid_size = e->size;
        } else if (equal(e->name, "quality")) {
            bit = 8; s->quality = e->value; s->quality_size = e->size;
        } else if (equal(e->name, "status")) {
            bit = 16;
            s->enabled = string(e->value, e->size, "okay") || string(e->value, e->size, "ok");
        }
        if (s->seen & bit) s->bad = 1;
        s->seen |= bit;
    } else if (s->match) {
        if (s->found || s->bad || (s->seen & 15) != 15 || !s->enabled ||
            !string(s->method, s->method_size, "smc") || s->fid_size != 2 ||
            s->fid[0] != 2 || s->fid[1] != 0x6a || s->quality_size != 2) return -1;
        lk_u32 quality = ((lk_u32)s->quality[0] << 8) | s->quality[1];
        if (!quality || quality > 1024) return -1;
        s->found = 1;
    }
    return 0;
}
int lk_platform_secure_rng_config(const struct lk_fdt *tree, struct lk_secure_rng_config *cfg)
{
    if (!cfg) return -1;
    *cfg = (struct lk_secure_rng_config){0};
    struct search s = {0};
    if (!tree || lk_fdt_visit(tree, visit, &s) || !s.found) return -1;
    /* Matching MiCode sec-rng.c: FAST SiP SMC32, u16 function 0x026a,
     * MT67XX_RNG_MAGIC. No direct access to secure TRNG registers. */
    *cfg = (struct lk_secure_rng_config){.fid = 0x8200026aU, .argument = 0x74726e67U};
    return 0;
}
