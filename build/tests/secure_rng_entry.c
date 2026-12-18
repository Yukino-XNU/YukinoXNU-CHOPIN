#include <lk/boot.h>
#include <lk/log.h>
#include <lk/secure_rng.h>
#include <lk/entropy.h>

volatile struct lk_boot_status lk_boot_status;
_Noreturn void lk_main(lk_u64 x0, lk_u64 x1, lk_u64 x2, lk_u64 x3, lk_u64 el, lk_u64 sctlr)
{
    (void)x0; (void)x1; (void)x2; (void)x3; (void)sctlr;
    lk_log_init();
    struct lk_smc_result raw = {{0}};
    lk_puts("YukinoXNU: SMC fixture NS-EL"); lk_putdec(el); lk_puts("\n");
    if (el != 1 && el != 2) goto fail;
    if (lk_smccc_smc32(0x8200026a, 0x74726e67, 0) != -1 ||
        lk_smccc_smc64(0xc200fffe, 1, 2, 3, 0) != -1) goto fail;
    register lk_u64 guard __asm__("x19") = 0x123456789abcdef0ULL;
    __asm__ volatile("" : "+r"(guard));
    int status = lk_smccc_smc32(0x8200026a, 0x74726e67, &raw);
    __asm__ volatile("" : "+r"(guard));
    if (status || guard != 0x123456789abcdef0ULL || raw.a[0] != 1 || raw.a[1] != 2 ||
        raw.a[2] != 3 || raw.a[3] != 4) goto fail;
    struct lk_secure_rng_config cfg = {0x8200026a, 0x74726e67};
    struct lk_secure_rng_report r;
    if (lk_secure_rng_probe(&cfg, &r) || r.calls != 4 || r.bytes != 64) goto fail;
    cfg.fid = 0x8200026b;
    if (!lk_secure_rng_probe(&cfg, &r) || r.calls != 32 || r.stage != 3) goto fail;
    cfg.fid = 0x8200026c;
    if (lk_secure_rng_probe(&cfg, &r) != -2 || r.error != 0xffffffff || r.calls != 1) goto fail;
    cfg.fid = 0x8200026d;
    if (lk_secure_rng_probe(&cfg, &r) != -3 || r.calls != 2) goto fail;
    cfg.fid = 0x8200026e;
    if (lk_secure_rng_probe(&cfg, &r) != -2 || r.calls != 1) goto fail;
    cfg.fid = 0x8200026f;
    if (lk_secure_rng_probe(&cfg, &r) || r.bytes != 64) goto fail;
    raw=(struct lk_smc_result){{0x55,0x66,0x77,0x88}};
    if(lk_smccc_smc64(0x8200026a,1,2,3,&raw)!=-1 || raw.a[0]!=0x55 ||
       raw.a[1]!=0x66 || raw.a[2]!=0x77 || raw.a[3]!=0x88)goto fail;
    __asm__ volatile("" : "+r"(guard));
    status=lk_smccc_smc64(0xc200fffe,0x123456789abcdef0ULL,
                          0xfedcba9876543210ULL,0x55aa33cc77ee1199ULL,&raw);
    __asm__ volatile("" : "+r"(guard));
    if(status || guard!=0x123456789abcdef0ULL || raw.a[0] ||
       raw.a[1]!=0x123456789abcdef0ULL || raw.a[2]!=0xfedcba9876543210ULL ||
       raw.a[3]!=0x55aa33cc77ee1199ULL)goto fail;
    /* The exact production seed path must reach the fixture at both ELs.
     * This deterministic EL3 server tests the ABI, not random quality. */
    cfg.fid=0x8200026a;
    unsigned char seed[LK_ENTROPY_SEED_SIZE];
    if(lk_secure_rng_configure(&cfg) || lk_entropy_seed(seed))goto fail;
    lk_entropy_clear(seed);
    for(unsigned i=0;i<sizeof(seed);++i)if(seed[i])goto fail;
    lk_puts("YukinoXNU: firmware seed transport PASS (deterministic fixture only)\n");
    lk_puts("YukinoXNU: SMC64 fixture PASS (full-width arguments and callee-saved register)\n");
    lk_puts("YukinoXNU: SMC32 fixture PASS (deterministic ABI test; not an entropy source)\n");
    goto done;
fail:
    lk_puts("YukinoXNU: SMC32 fixture FAILED\n");
done:
    for (;;) __asm__ volatile("wfe");
}
