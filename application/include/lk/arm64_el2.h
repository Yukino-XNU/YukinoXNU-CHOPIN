/* Shared cold EL2 -> EL1 setup for the loader and PSCI secondary entry.
 * Only for a cold boot without a live stage-2/VHE environment. No stack use;
 * tmp/features are scratch, so boot_args/context registers stay untouched.
 */
#pragma once
#if defined(__ASSEMBLER__) || defined(ASSEMBLER)
.macro lk_el2_prepare tmp, features
    mov \tmp, #(1 << 31) /* RW=1, VM/TGE/interrupt routing/SMC trap disabled. */
    mrs \features, id_aa64isar1_el1
    tst \features, #0xff0 /* APA/API: do not trap supported PAuth at EL1. */
    b.eq .Llk_no_pauth\@
    orr \tmp, \tmp, #(1 << 40)
    orr \tmp, \tmp, #(1 << 41)
.Llk_no_pauth\@:
    msr hcr_el2, \tmp
    isb
    msr vttbr_el2, xzr
    mov \tmp, #0x33ff /* Architectural RES1 bits; FP/SIMD traps clear. */
    msr cptr_el2, \tmp
    msr mdcr_el2, xzr
    msr hstr_el2, xzr
    /* ARMv9 cold reset does not promise zero FGT/HCX trap controls. XNU
     * programs EL1 debug, translation and timer state directly; there is no
     * resident EL2 handler to emulate an inherited trap. Optional registers
     * are accessed only after their architectural feature check. */
    mrs \features, id_aa64mmfr1_el1
    ubfx \features, \features, #40, #4 /* HCX */
    cbz \features, .Llk_no_hcx\@
    msr S3_4_C1_C2_2, xzr /* HCRX_EL2: no inherited TALLINT/FnXS. */
.Llk_no_hcx\@:
    mrs \features, id_aa64mmfr0_el1
    ubfx \features, \features, #56, #4 /* FGT */
    cbz \features, .Llk_no_fgt\@
    msr S3_4_C1_C1_4, xzr /* HFGRTR_EL2 */
    msr S3_4_C1_C1_5, xzr /* HFGWTR_EL2 */
    msr S3_4_C1_C1_6, xzr /* HFGITR_EL2 */
    msr S3_4_C3_C1_4, xzr /* HDFGRTR_EL2 */
    msr S3_4_C3_C1_5, xzr /* HDFGWTR_EL2 */
    /* Negative-polarity SPE/BRBE/SME controls stay disabled: this XNU
     * profile uses none of those extensions. Core EL1 traps are all clear. */
    mrs \features, id_aa64pfr0_el1
    ubfx \features, \features, #44, #4 /* AMU */
    cbz \features, .Llk_no_fgt\@
    msr S3_4_C3_C1_6, xzr /* HAFGRTR_EL2 */
.Llk_no_fgt\@:
    isb
    /* An inherited Limited Ordering Region can constrain EL1 only once its
     * MMU is active. Do not carry firmware's region policy into the OS. */
    mrs \features, id_aa64mmfr1_el1
    ubfx \features, \features, #16, #4 /* LO */
    cbz \features, .Llk_no_lor\@
    msr S3_0_C10_C4_3, xzr /* LORC_EL1 */
.Llk_no_lor\@:
    /* EL1 reads the virtual identity registers even with stage 2 disabled. */
    mrs \tmp, midr_el1
    msr vpidr_el2, \tmp
    mrs \tmp, mpidr_el1
    msr vmpidr_el2, \tmp
    mov \tmp, #3
    msr cnthctl_el2, \tmp
    msr cntvoff_el2, xzr
    mrs \features, id_aa64pfr0_el1
    ubfx \features, \features, #24, #4
    cbz \features, .Llk_no_gic\@
    mrs \tmp, S3_4_C12_C9_5 /* ICC_SRE_EL2 */
    orr \tmp, \tmp, #1
    orr \tmp, \tmp, #8
    msr S3_4_C12_C9_5, \tmp
    isb
    mrs \tmp, S3_4_C12_C9_5
    tbz \tmp, #0, .Llk_no_gic\@ /* EL3 may deny SRE; do not UNDEF on ICH. */
    msr S3_4_C12_C11_0, xzr /* ICH_HCR_EL2: physical GIC, no virtual IRQs. */
.Llk_no_gic\@:
    isb
.endm
#endif
