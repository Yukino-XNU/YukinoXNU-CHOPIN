#include <lk/secure_rng.h>
#include <lk/entropy.h>

int lk_secure_rng_probe(const struct lk_secure_rng_config *cfg, struct lk_secure_rng_report *r)
{
    if (!r) return -1;
    *r = (struct lk_secure_rng_report){.stage = 1};
    if (!cfg || (cfg->fid & 0xffff0000U) != 0x82000000U || !cfg->argument) return -1;
    unsigned char samples[64] = {0};
    int status = -1;
    while (r->calls < 32 && r->bytes < sizeof(samples)) {
        struct lk_smc_result raw = {0};
        r->stage = 2;
        ++r->calls;
        int call = lk_smccc_smc32(cfg->fid, cfg->argument, &raw);
        lk_u32 words[4], any = 0;
        for (unsigned i = 0; i < 4; ++i) {
            words[i] = (lk_u32)raw.a[i]; /* Upper halves are unspecified in SMC32. */
            ((volatile lk_u64 *)raw.a)[i] = 0;
            any |= words[i];
        }
        /* The matching vendor driver returns data, not a separate status.
         * Conservatively refuse reserved SiP error values in a0, even though
         * a true random word can rarely equal one. Never credit an error. */
        if (call || words[0] >= 0xfffffffcU) {
            if (!call) r->error = words[0];
            status = -2;
        } else if (!any) {
            r->stage = 3;
        } else {
            r->stage = 4;
            for (unsigned i = 0; i < 16; ++i)
                samples[r->bytes + i] = (unsigned char)(words[i / 4] >> ((i % 4) * 8));
            int repeated = 0;
            for (lk_u32 at = 0; at < r->bytes; at += 16) {
                unsigned difference = 0;
                for (unsigned j = 0; j < 16; ++j)
                    difference |= samples[at + j] ^ samples[r->bytes + j];
                if (!difference) repeated = 1;
            }
            if (!repeated) { r->bytes += 16; status = r->bytes == 64 ? 0 : -1; }
            else status = -3;
        }
        for (unsigned i = 0; i < 4; ++i) ((volatile lk_u32 *)words)[i] = 0;
        if (status == -2 || status == -3) break;
    }
    lk_entropy_clear(samples);
    if (!status) r->stage = 5;
    return status;
}
