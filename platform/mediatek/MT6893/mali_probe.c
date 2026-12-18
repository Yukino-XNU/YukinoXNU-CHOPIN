/* SPDX-License-Identifier: GPL-2.0-only
 * MT6893 (xiaomi-chopin) Mali-G77 MC9 Phase 1 hardware bring-up & probe.
 * Cross-checked against /root/yx/chopin-kernel (HEAD):
 *  - arch/arm64/boot/dts/mediatek/mt6893.dts
 *  - drivers/clk/mediatek/clk-mt6885.c & include/dt-bindings/clock/mt6885-clk.h
 *  - drivers/clk/mediatek/clk-mt6885-pg.c
 *  - drivers/misc/mediatek/base/power/gpufreq_v1/mt6893/mtk_gpufreq_plat.c
 *  - drivers/misc/mediatek/base/power/include/gpufreq_v1/mt6893/mtk_gpufreq_internal_plat.h
 *  - include/linux/mfd/mt6359p/registers.h & drivers/regulator/mt6359-regulator.c
 *  - include/linux/mfd/mt6315/registers.h & drivers/regulator/mt6315-regulator.c
 *  - mali-r25p0: mali_kbase_gpu_regmap.h & mali_kbase_gpu_regmap_jm.h
 */
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <lk/xnu_irq.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <machine/machine_routines.h>
#include <stdint.h>
#include <stddef.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

extern int chopin_is_qemu;
extern unsigned long ml_io_map(unsigned long phys_addr, unsigned long size);
extern uint64_t kvtophys(unsigned long va);
extern int yukino_pwrap_read16(unsigned int addr, unsigned short *out);
extern int yukino_pwrap_write16(unsigned int addr, unsigned short val);

/* Physical base addresses (mt6893.dts) */
#define MT6893_TOPCKGEN_PHYS    0x10000000UL /* mt6893.dts L615 */
#define MT6893_INFRACFG_PHYS    0x10001000UL /* mt6893.dts L621, L669 */
#define MT6893_SPM_PHYS         0x10006000UL /* mt6893.dts L670 */
#define MT6893_APMIXED_PHYS     0x1000C000UL /* mt6893.dts L876: apmixed@1000c000 */
#define MT6893_PMIF_SPMI_PHYS   0x10027000UL /* mt6893.dts L6410 */
#define MT6893_MALI_PHYS        0x13000000UL /* mt6893.dts L3124 (size 0x4000) */
#define MT6893_MFGCFG_PHYS      0x13FBF000UL /* mt6893.dts L3200 (size 0x1000) */
#define MT6893_MALI_GPU_INTID   (32U + 362U) /* mt6893.dts L3126: SPI 362 */

/* MT6359P VSRAM_GPU = ldo_vsram_others (mt6893.dts L3175, mt6359p/registers.h) */
#define MT6359_LDO_VSRAM_OTHERS_ELR     0x1B48U /* L1291, L18944: RG_VOSEL [6:0] */
#define MT6359_LDO_VSRAM_OTHERS_CON0    0x1F08U /* L1596, L25412: RG_EN [0] */
#define MT6359_LDO_VSRAM_OTHERS_MON     0x1F0CU /* L1598, L25456: DA_B_EN [0] */
#define MT6359_LDO_VSRAM_OTHERS_VOSEL1  0x1F10U /* L1600, L25508: DA_VOSEL [14:8] */
#define VSRAM_GPU_750MV_SEL             40U     /* mt6359-regulator.c L994: 500+40*6.25=750mV */

/* MT6315 slave 7 VGPU = mt6315_7_vbuck1 (mt6893.dts L3174, mt6315/registers.h) */
#define MT6315_VGPU_SLAVE               7U
#define MT6315_BUCK_TOP_CON0_SET        0x1441U /* L369, L3143: VBUCK1_EN [0] */
#define MT6315_BUCK_TOP_ELR0            0x1449U /* L375, L3195: RG_VOSEL [7:0] */
#define MT6315_BUCK_VBUCK1_DBG0         0x1499U /* L416, L3535: DA_VOSEL [7:0] */
#define MT6315_BUCK_VBUCK1_DBG4         0x149DU /* L420, L3551: DA_EN [0] */
#define VGPU_750MV_SEL                  0x78U   /* mt6315-regulator.c L326: linear_min_sel=0x30, 0x78*6.25=750mV */
#define VGPU_IDLE_600MV_SEL             0x60U   /* 0x60*6.25=600mV safe parked idle rail */

/* Mali-G77 MMU (AS0) & Job Manager (JS1) registers (mali-r25p0 regmap.h & regmap_jm.h) */
#define MT6893_MALI_MMU_INTID   (32U + 363U) /* mt6893.dts L3128: SPI 363 */
#define MT6893_MALI_JOB_INTID   (32U + 364U) /* mt6893.dts L3130: SPI 364 */
#define MALI_CMD_CYCLE_CNT_ON   0x005U  /* regmap_jm.h L256 */
#define MALI_JOB_IRQ_RAWSTAT    0x1000U /* regmap.h L162, L166 */
#define MALI_JOB_IRQ_CLEAR      0x1004U /* regmap.h L167 */
#define MALI_JOB_IRQ_MASK       0x1008U /* regmap.h L168 */
#define MALI_JOB_IRQ_STATUS     0x100CU /* regmap.h L169 */
#define MALI_JS1_STATUS         0x18A4U /* JOB_SLOT1(0x1880)+JS_STATUS(0x24) */
#define MALI_JS1_HEAD_NEXT_LO   0x18C0U /* +0x40 */
#define MALI_JS1_HEAD_NEXT_HI   0x18C4U /* +0x44 */
#define MALI_JS1_AFF_NEXT_LO    0x18D0U /* +0x50 */
#define MALI_JS1_AFF_NEXT_HI    0x18D4U /* +0x54 */
#define MALI_JS1_CFG_NEXT       0x18D8U /* +0x58 */
#define MALI_JS1_CMD_NEXT       0x18E0U /* +0x60 */
#define MALI_MMU_IRQ_CLEAR      0x2004U /* regmap.h L173, L177 */
#define MALI_MMU_IRQ_MASK       0x2008U /* regmap.h L178 */
#define MALI_MMU_IRQ_STATUS     0x200CU /* regmap.h L179 */
#define MALI_AS0_TRANSTAB_LO    0x2400U /* regmap.h L181, L202 */
#define MALI_AS0_TRANSTAB_HI    0x2404U
#define MALI_AS0_MEMATTR_LO     0x2408U /* regmap.h L204 */
#define MALI_AS0_MEMATTR_HI     0x240CU
#define MALI_AS0_LOCKADDR_LO    0x2410U /* regmap.h L206 */
#define MALI_AS0_LOCKADDR_HI    0x2414U /* regmap.h L207 */
#define MALI_AS0_COMMAND        0x2418U /* regmap.h L208: 1=UPDATE */
#define MALI_AS0_FAULTSTATUS    0x241CU /* regmap.h L209 */
#define MALI_AS0_STATUS         0x2428U /* regmap.h L212: bit0=AS_ACTIVE */
#define MALI_AS0_TRANSCFG_LO    0x2430U /* regmap.h L215 */
#define MALI_AS0_TRANSCFG_HI    0x2434U
#define MALI_JOB_MAGIC          0xDEADBEEFCAFEBABEULL
/* Multi-AS & Multi-JS macros (mali_kbase_gpu_regmap.h L181-216, L313; regmap_jm.h L87-165) */
#define MALI_JS_FEAT_REG(n)     (0x0C0U + ((n) << 2))
#define MALI_JS_REG(n, r)       (0x1800U + ((n) << 7) + (r))
#define MALI_JS_CMD             0x20U  /* JS_COMMAND: 3=HARD_STOP */
#define MALI_JS_ST              0x24U  /* JS_STATUS */
#define MALI_JS_HEAD_LO         0x40U
#define MALI_JS_HEAD_HI         0x44U
#define MALI_JS_AFF_LO          0x50U
#define MALI_JS_AFF_HI          0x54U
#define MALI_JS_CFG             0x58U
#define MALI_JS_CMD_N           0x60U
#define MALI_AS_REG(n, r)       (0x2400U + ((n) << 6) + (r))
#define MALI_AS_TT_LO           0x00U
#define MALI_AS_TT_HI           0x04U
#define MALI_AS_MA_LO           0x08U
#define MALI_AS_MA_HI           0x0CU
#define MALI_AS_LOCK_LO         0x10U
#define MALI_AS_LOCK_HI         0x14U
#define MALI_AS_CMD             0x18U
#define MALI_AS_FSTAT           0x1CU
#define MALI_AS_FADDR_LO        0x20U
#define MALI_AS_FADDR_HI        0x24U
#define MALI_AS_STAT            0x28U
#define MALI_AS_TCFG_LO         0x30U
#define MALI_AS_TCFG_HI         0x34U

/* TOPCKGEN TOP_MUX_MFG (mt6885-clk.h L845, L863-865; clk-mt6885.c L789, L1263, L1608) */
#define TOP_CLK_CFG_UPDATE      0x004U
#define TOP_CLK_CFG_5           0x060U
#define TOP_CLK_CFG_5_SET       0x064U
#define TOP_CLK_CFG_5_CLR       0x068U
#define TOP_MUX_MFG_SHIFT       8U
#define TOP_MUX_MFG_MASK        (0x3U << 8)
#define TOP_MUX_MFG_GATE_BIT    (1U << 15)
#define TOP_MUX_MFG_UPD_BIT     (1U << 21)
#define TOP_MUX_MFG_PARENT_PLL  1U /* mfgpll_ck (clk-mt6885.c L789) */
#define TOP_MUX_MFG_PARENT_SAFE 3U /* mainpll_d5_d2 (~218.4 MHz) */

/* APMIXEDSYS MFGPLL (clk-mt6885.c L139-141, L3964-3966; clk-pll.c L28-29, L251-286;
 * mtk_gpufreq_plat.c L2536-2658; mtk_gpufreq_internal_plat.h L351-393):
 * 650 MHz: VCO=2600 MHz, POSDIV=4 (enc=2), N_INFO=100 (0x64), DDS=0x64<<14=0x00190000
 * Safe at VGPU=750mV / VSRAM_GPU=750mV (OPP8=836MHz@750mV, OPP24=675MHz@650mV). */
#define MFGPLL_CON0             0x268U /* BIT(0)=EN */
#define MFGPLL_CON1             0x26CU /* [31]=PCW_CHG, [26:24]=POSDIV, [21:0]=PCW */
#define MFGPLL_CON3             0x274U /* BIT(0)=PWR_ON, BIT(1)=ISO_EN */
#define MFGPLL_832MHZ_CON1      (0x80000000U | (2U << 24) | (128U << 14))

/* SPM MTCMOS MFG0..MFG6 (clk-mt6885-pg.c L166-179, L263-271, L544-550) */
#define SPM_POWERON_CONFIG_EN   0x000U
#define SPM_PROJECT_CODE_EN     ((0xB16U << 16) | 0x1U)
#define SPM_PWR_STATUS          0x16CU
#define SPM_PWR_STATUS_2ND      0x170U
#define SPM_MFG0_PWR_CON        0x308U /* MFG0..MFG6 spaced by +4 */
#define SPM_PWR_RST_B           (1U << 0)
#define SPM_PWR_ISO             (1U << 1)
#define SPM_PWR_ON              (1U << 2)
#define SPM_PWR_ON_2ND          (1U << 3)
#define SPM_PWR_CLK_DIS         (1U << 4)
#define SPM_SRAM_PDN            (1U << 8)
#define SPM_SRAM_PDN_ACK        (1U << 12)

/* INFRACFG_AO MFG1 Bus Protect release (clk-mt6885-pg.c L209-257, L297-315, L1578-1600) */
#define INFRA_PROTECTEN_CLR     0x02A4U
#define INFRA_PROTECTEN_1_CLR   0x02ACU
#define INFRA_PROTECTEN_2_CLR   0x0718U
#define INFRA_SUB_VDNR_CLR      0x0BBCU
#define MFG1_PROT_STEP2_0_MASK  ((1U << 21) | (1U << 22))
#define MFG1_PROT_STEP2_1_MASK  (1U << 7)
#define MFG1_PROT_STEP2_2_MASK  ((1U << 17) | (1U << 19))
#define MFG1_PROT_STEP1_0_MASK  ((1U << 19) | (1U << 20) | (1U << 21))
#define MFG1_PROT_STEP1_1_MASK  ((1U << 5) | (1U << 6))

/* MFGCFG_BG3D & External CG / Timestamp (clk-mt6885.c L222-224; mtk_gpufreq_plat.c L631-710) */
#define MFGCFG_CG_CLR           0x008U
#define MFGCFG_EXT_CG_0         0x020U
#define MFGCFG_EXT_CG_1         0x024U
#define MFGCFG_EXT_CG_2         0x02CU
#define MFGCFG_EXT_CG_3         0x0B0U
#define MFGCFG_EXT_CG_4         0x0B4U
#define MFGCFG_TIMESTAMP_EN     0x130U

/* Mali-G77 Valhall registers (mali_kbase_gpu_regmap.h & mali_kbase_gpu_regmap_jm.h) */
#define MALI_GPU_ID             0x000U
#define MALI_AS_PRESENT         0x018U
#define MALI_JS_PRESENT         0x01CU
#define MALI_GPU_IRQ_RAWSTAT    0x020U
#define MALI_GPU_IRQ_CLEAR      0x024U
#define MALI_GPU_IRQ_MASK       0x028U
#define MALI_GPU_IRQ_STATUS     0x02CU
#define MALI_GPU_COMMAND        0x030U
#define MALI_SHADER_PRESENT_LO  0x100U
#define MALI_TILER_PRESENT_LO   0x110U
#define MALI_L2_PRESENT_LO      0x120U
#define MALI_SHADER_READY_LO    0x140U
#define MALI_TILER_READY_LO     0x150U
#define MALI_L2_READY_LO        0x160U
#define MALI_SHADER_PWRON_LO    0x180U
#define MALI_TILER_PWRON_LO     0x190U
#define MALI_L2_PWRON_LO        0x1A0U
#define MALI_SHADER_PWROFF_LO   0x1C0U
#define MALI_TILER_PWROFF_LO    0x1D0U
#define MALI_L2_PWROFF_LO       0x1E0U
#define MALI_CMD_SOFT_RESET     0x001U
#define MALI_IRQ_RESET_DONE     (1U << 8)
#define MALI_JM_CONFIG          0xF00U  /* [19:16] IDVS_GROUP_SIZE */
#define MALI_SHADER_CONFIG      0xF04U  /* [29] SC_VAR_ALGORITHM (TTRX_2968_TTRX_3162) */

static unsigned long g_top_va, g_infra_va, g_spm_va, g_apmixed_va, g_spmi_va, g_mfgcfg_va, g_mali_va;
static volatile uint32_t g_mali_irq_cnt;
static int g_gpu_probed, g_gpu_err = -1;
static volatile int g_mali_pm_lock;
static volatile int g_spmi_lock;
static volatile int g_cpu_dvfs_lock;
static inline void spmi_lock_acq(void) { while (__atomic_exchange_n(&g_spmi_lock, 1, __ATOMIC_ACQUIRE)) __asm__ volatile("yield"); }
static inline void spmi_lock_rel(void) { __atomic_store_n(&g_spmi_lock, 0, __ATOMIC_RELEASE); }
static volatile int g_mali_sleeping;
static char g_gpu_cached[256];
static uint32_t g_mali_hw_info[9]; /* id, sh, l2, ti, as, js, clk, vgpu, vsram */

static inline uint64_t cnt_now(void)
{
    uint64_t c;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(c));
    return c;
}

static uint64_t us_to_ticks(uint32_t us)
{
    uint64_t f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return (f * (uint64_t)us) / 1000000ULL;
}

static void udelay_cnt(uint32_t us)
{
    uint64_t s = cnt_now(), dt = us_to_ticks(us);
    while ((cnt_now() - s) < dt)
        __asm__ volatile("yield" ::: "memory");
}

static __attribute__((noinline)) uint32_t rd32(unsigned long addr)
{
    uint32_t v = *(volatile uint32_t *)addr;
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}

static __attribute__((noinline)) void wr32(unsigned long addr, uint32_t val)
{
    __asm__ volatile("dmb oshst" ::: "memory");
    *(volatile uint32_t *)addr = val;
    __asm__ volatile("dsb osh" ::: "memory");
}

/* PMIF_SPMI SWINF_2 protocol (mt6893.dts L6410; verified in kernel_framebuffer.cpp L219-314) */
static int spmi_wait_fsm(unsigned long base, uint32_t want)
{
    uint64_t t0 = cnt_now(), lim = us_to_ticks(10000U);
    for (uint32_t n = 0; n < 200000U; ++n) {
        uint32_t sta = rd32(base + 0x0CA8U);
        if (((sta >> 1) & 7U) == want)
            return 0;
        if (cnt_now() - t0 >= lim)
            break;
    }
    return -1;
}

static int spmi_prep_idle(unsigned long base)
{
    uint32_t init = rd32(base + 0x0000U);
    uint32_t iss  = rd32(base + 0x03B4U);
    if (!(init & 1U) || !(iss & 1U))
        return -1;
    if (spmi_wait_fsm(base, 0U)) {
        uint32_t sta = rd32(base + 0x0CA8U);
        if (((sta >> 1) & 7U) == 6U) {
            wr32(base + 0x0CA4U, 1U);
            if (spmi_wait_fsm(base, 0U))
                return -2;
        } else {
            return -2;
        }
    }
    return 0;
}

static int spmi_read8(unsigned long base, uint32_t slave, uint32_t addr, uint8_t *out)
{
    int rc = spmi_prep_idle(base);
    if (rc) return rc;
    wr32(base + 0x0C80U, (3U << 30) | ((slave & 0xFU) << 24) | (addr & 0xFFFFU));
    if (spmi_wait_fsm(base, 6U)) return -3;
    uint32_t rdata = rd32(base + 0x0C94U);
    wr32(base + 0x0CA4U, 1U);
    if (spmi_wait_fsm(base, 0U)) return -4;
    *out = (uint8_t)(rdata & 0xFFU);
    return 0;
}

static int spmi_write8(unsigned long base, uint32_t slave, uint32_t addr, uint8_t val)
{
    int rc = spmi_prep_idle(base);
    if (rc) return rc;
    wr32(base + 0x0C84U, (uint32_t)val);
    wr32(base + 0x0C80U, (3U << 30) | (1U << 29) | ((slave & 0xFU) << 24) | (addr & 0xFFFFU));
    if (spmi_wait_fsm(base, 0U)) return -3;
    return 0;
}

/* Step 1: Enable VSRAM_GPU (MT6359P) strictly BEFORE VGPU (MT6315 slave 7) */
static int gpu_rails_on(unsigned *vsram_mv, unsigned *vgpu_mv)
{
    uint16_t elr = 0, con0 = 0, mon = 0, vosel1 = 0;
    if (yukino_pwrap_read16(MT6359_LDO_VSRAM_OTHERS_ELR, &elr)) return -10;
    if (yukino_pwrap_write16(MT6359_LDO_VSRAM_OTHERS_ELR,
                             (uint16_t)((elr & ~0x7FU) | VSRAM_GPU_750MV_SEL)))
        return -11;
    if (yukino_pwrap_read16(MT6359_LDO_VSRAM_OTHERS_CON0, &con0)) return -12;
    if (yukino_pwrap_write16(MT6359_LDO_VSRAM_OTHERS_CON0, (uint16_t)(con0 | 0x1U)))
        return -13;

    uint64_t t0 = cnt_now(), lim = us_to_ticks(10000U);
    for (;;) {
        if (!yukino_pwrap_read16(MT6359_LDO_VSRAM_OTHERS_MON, &mon) && (mon & 1U))
            break;
        if (cnt_now() - t0 >= lim)
            return -14;
        udelay_cnt(50U);
    }
    if (!yukino_pwrap_read16(MT6359_LDO_VSRAM_OTHERS_VOSEL1, &vosel1))
        *vsram_mv = 500U + ((((unsigned)vosel1 >> 8) & 0x7FU) * 625U) / 100U;

    udelay_cnt(200U);

    if (spmi_write8(g_spmi_va, MT6315_VGPU_SLAVE, MT6315_BUCK_TOP_ELR0, VGPU_750MV_SEL))
        return -15;
    if (spmi_write8(g_spmi_va, MT6315_VGPU_SLAVE, MT6315_BUCK_TOP_CON0_SET, 0x01U))
        return -16;

    uint8_t dbg4 = 0, dbg0 = 0;
    t0 = cnt_now();
    for (;;) {
        if (!spmi_read8(g_spmi_va, MT6315_VGPU_SLAVE, MT6315_BUCK_VBUCK1_DBG4, &dbg4) &&
            (dbg4 & 1U)) {
            if (!spmi_read8(g_spmi_va, MT6315_VGPU_SLAVE, MT6315_BUCK_VBUCK1_DBG0, &dbg0) &&
                dbg0 == VGPU_750MV_SEL)
                break;
        }
        if (cnt_now() - t0 >= lim) {
            if (!(dbg4 & 1U)) return -17;
            break;
        }
        udelay_cnt(50U);
    }
    if (!spmi_read8(g_spmi_va, MT6315_VGPU_SLAVE, MT6315_BUCK_VBUCK1_DBG0, &dbg0))
        *vgpu_mv = ((unsigned)dbg0 * 625U) / 100U;

    udelay_cnt(500U);
    return 0;
}

static void gpu_top_mux_switch(uint32_t parent)
{
    wr32(g_top_va + TOP_CLK_CFG_5_CLR, TOP_MUX_MFG_MASK | TOP_MUX_MFG_GATE_BIT);
    wr32(g_top_va + TOP_CLK_CFG_5_SET, parent << TOP_MUX_MFG_SHIFT);
    wr32(g_top_va + TOP_CLK_CFG_UPDATE, TOP_MUX_MFG_UPD_BIT);

    uint64_t t0 = cnt_now(), lim = us_to_ticks(5000U);
    while (rd32(g_top_va + TOP_CLK_CFG_UPDATE) & TOP_MUX_MFG_UPD_BIT) {
        if (cnt_now() - t0 >= lim)
            break;
        udelay_cnt(10U);
    }
    udelay_cnt(50U);
}

/* Step 2: Park TOP_MUX_MFG on mainpll_d5_d2, lock MFGPLL to 650 MHz, switch to mfgpll_ck */
static int gpu_top_mux_on(unsigned *out_clk_mhz)
{
    gpu_top_mux_switch(TOP_MUX_MFG_PARENT_SAFE);
    if (rd32(g_top_va + TOP_CLK_CFG_5) & TOP_MUX_MFG_GATE_BIT)
        return -19;

    /* Power on MFGPLL (clk-pll.c L251-286) and program 650 MHz (mtk_gpufreq_plat.c L2655) */
    uint32_t con3 = rd32(g_apmixed_va + MFGPLL_CON3) | 1U;
    wr32(g_apmixed_va + MFGPLL_CON3, con3);         /* PWR_ON = 1 */
    udelay_cnt(5U);
    wr32(g_apmixed_va + MFGPLL_CON3, con3 & ~2U);   /* ISO_EN = 0 */
    udelay_cnt(5U);
    wr32(g_apmixed_va + MFGPLL_CON1, MFGPLL_832MHZ_CON1);
    wr32(g_apmixed_va + MFGPLL_CON0, rd32(g_apmixed_va + MFGPLL_CON0) | 1U); /* EN = 1 */
    udelay_cnt(40U);

    gpu_top_mux_switch(TOP_MUX_MFG_PARENT_PLL);
    uint32_t cfg5 = rd32(g_top_va + TOP_CLK_CFG_5);
    if (cfg5 & TOP_MUX_MFG_GATE_BIT)
        return -19;

    unsigned mhz = 218U;
    if (((cfg5 & TOP_MUX_MFG_MASK) >> TOP_MUX_MFG_SHIFT) == TOP_MUX_MFG_PARENT_PLL &&
        (rd32(g_apmixed_va + MFGPLL_CON0) & 1U)) {
        uint32_t con1 = rd32(g_apmixed_va + MFGPLL_CON1);
        unsigned posdiv_pow = (con1 >> 24) & 7U;
        uint32_t pcw = con1 & 0x3FFFFFU;
        mhz = (unsigned)(((uint64_t)pcw * 26ULL) >> (14U + posdiv_pow));
    }
    if (out_clk_mhz) *out_clk_mhz = mhz;
    return 0;
}

/* Step 3: SPM MTCMOS MFG0..MFG6 power-on + MFG1 Bus Protect release */
static int spm_mfg_on(unsigned idx)
{
    unsigned long con = g_spm_va + SPM_MFG0_PWR_CON + idx * 4UL;
    uint32_t sta_mask = 1U << (2U + idx);

    if ((rd32(g_spm_va + SPM_PWR_STATUS) & sta_mask) &&
        (rd32(g_spm_va + SPM_PWR_STATUS_2ND) & sta_mask) &&
        !(rd32(con) & (SPM_PWR_ISO | SPM_SRAM_PDN_ACK)))
        return 0;

    wr32(con, rd32(con) | SPM_PWR_ON);
    wr32(con, rd32(con) | SPM_PWR_ON_2ND);

    uint64_t t0 = cnt_now(), lim = us_to_ticks(20000U);
    while (((rd32(g_spm_va + SPM_PWR_STATUS) & sta_mask) != sta_mask) ||
           ((rd32(g_spm_va + SPM_PWR_STATUS_2ND) & sta_mask) != sta_mask)) {
        if (cnt_now() - t0 >= lim)
            return -20 - (int)idx;
        udelay_cnt(10U);
    }

    wr32(con, rd32(con) & ~SPM_PWR_CLK_DIS);
    wr32(con, rd32(con) & ~SPM_PWR_ISO);
    wr32(con, rd32(con) | SPM_PWR_RST_B);
    wr32(con, rd32(con) & ~SPM_SRAM_PDN);

    t0 = cnt_now();
    while (rd32(con) & SPM_SRAM_PDN_ACK) {
        if (cnt_now() - t0 >= lim)
            return -30 - (int)idx;
        udelay_cnt(10U);
    }
    return 0;
}

static int gpu_mtcmos_and_cg_on(unsigned *mfg_mask)
{
    wr32(g_spm_va + SPM_POWERON_CONFIG_EN, SPM_PROJECT_CODE_EN);

    int rc = spm_mfg_on(0U);
    if (rc) return rc;

    rc = spm_mfg_on(1U);
    if (rc) return rc;

    static const uint32_t k_prot[5][2] = {
        { INFRA_PROTECTEN_CLR,   MFG1_PROT_STEP2_0_MASK },
        { INFRA_PROTECTEN_2_CLR, MFG1_PROT_STEP2_1_MASK },
        { INFRA_SUB_VDNR_CLR,    MFG1_PROT_STEP2_2_MASK },
        { INFRA_PROTECTEN_1_CLR, MFG1_PROT_STEP1_0_MASK },
        { INFRA_PROTECTEN_2_CLR, MFG1_PROT_STEP1_1_MASK },
    };
    for (unsigned i = 0; i < 5U; ++i) wr32(g_infra_va + k_prot[i][0], k_prot[i][1]);

    for (unsigned i = 2U; i <= 6U; ++i) {
        rc = spm_mfg_on(i);
        if (rc) break;
    }

    *mfg_mask = ((rd32(g_spm_va + SPM_PWR_STATUS) & rd32(g_spm_va + SPM_PWR_STATUS_2ND)) >> 2) & 0x7FU;
    if (rc) return rc;

    wr32(g_mfgcfg_va + MFGCFG_CG_CLR, 0x1U);
    static const uint32_t k_cg[5][3] = {
        { MFGCFG_EXT_CG_0, 0U, 0xFU << 22 },
        { MFGCFG_EXT_CG_2, 0U, 0xFU << 12 },
        { MFGCFG_EXT_CG_3, (1U << 10) | (1U << 9) | (1U << 19) | (1U << 8), 0U },
        { MFGCFG_EXT_CG_4, 0U, 1U << 4 },
        { MFGCFG_EXT_CG_1, 0U, 1U },
    };
    for (unsigned i = 0; i < 5U; ++i)
        wr32(g_mfgcfg_va + k_cg[i][0], (rd32(g_mfgcfg_va + k_cg[i][0]) & ~k_cg[i][1]) | k_cg[i][2]);
    wr32(g_mfgcfg_va + MFGCFG_TIMESTAMP_EN, 0x1U);
    udelay_cnt(100U);
    return 0;
}

static void mali_gpu_irq_handler(unsigned intid, void *ctx)
{
    (void)intid;
    unsigned long mali = (unsigned long)ctx;
    uint32_t st = rd32(mali + MALI_GPU_IRQ_STATUS);
    g_mali_irq_cnt++;
    wr32(mali + MALI_GPU_IRQ_CLEAR, st ? st : 0xFFFFFFFFU);
}

static int mali_pwron_wait(unsigned long pwron_reg, unsigned long ready_reg, uint32_t mask)
{
    if (!mask) return 0;
    wr32(pwron_reg, mask);
    uint64_t t0 = cnt_now(), lim = us_to_ticks(50000U);
    while ((rd32(ready_reg) & mask) != mask) {
        if (cnt_now() - t0 >= lim)
            return -1;
        udelay_cnt(20U);
    }
    return 0;
}

static int mali_pwroff_wait(unsigned long pwroff_reg, unsigned long ready_reg, uint32_t mask)
{
    if (!mask) return 0;
    wr32(pwroff_reg, mask);
    uint64_t t0 = cnt_now(), lim = us_to_ticks(50000U);
    while ((rd32(ready_reg) & mask) != 0U) {
        if (cnt_now() - t0 >= lim)
            return -1;
        udelay_cnt(20U);
    }
    return 0;
}

static void gpu_vgpu_set_sel(uint8_t sel)
{
    if (!g_spmi_va) return;
    spmi_lock_acq();
    int wr_rc = spmi_write8(g_spmi_va, MT6315_VGPU_SLAVE, MT6315_BUCK_TOP_ELR0, sel);
    spmi_lock_rel();
    if (wr_rc) return;
    uint64_t t0 = cnt_now(), lim = us_to_ticks(5000U);
    uint8_t dbg0 = 0;
    for (;;) {
        spmi_lock_acq();
        int rd_rc = spmi_read8(g_spmi_va, MT6315_VGPU_SLAVE, MT6315_BUCK_VBUCK1_DBG0, &dbg0);
        spmi_lock_rel();
        if (!rd_rc && dbg0 == sel) break;
        if (cnt_now() - t0 >= lim) break;
        udelay_cnt(25U);
    }
}

void yukino_mali_set_power(int on);

void yukino_chopin_gpu_diag(char *buf, size_t cap)
{
    if (!buf || !cap) return;

    if (chopin_is_qemu) {
        snprintf(buf, cap,
            "st=skip err=0 id=0x0 sh=0x0/0x0 l2=0x0 ti=0x0 as=0x0 js=0x0 irq=0 vgpu=0 vsram=0 mfg=0x0");
        return;
    }

    int gpu_en = 0;
    if (!PE_parse_boot_argn("yukino-gpu", &gpu_en, sizeof(gpu_en)) || !gpu_en) {
        snprintf(buf, cap,
            "st=off err=0 id=0x0 sh=0x0/0x0 l2=0x0 ti=0x0 as=0x0 js=0x0 irq=0 vgpu=0 vsram=0 mfg=0x0");
        return;
    }

    if (__atomic_load_n(&g_gpu_probed, __ATOMIC_ACQUIRE)) {
        snprintf(buf, cap, "%s", g_gpu_cached);
        return;
    }

    unsigned vsram_mv = 0, vgpu_mv = 0, mfg_mask = 0, clk_mhz = 0;
    uint32_t gpu_id = 0, sh_p = 0, sh_r = 0, l2_p = 0, l2_r = 0, ti_p = 0, ti_r = 0;
    uint32_t as_p = 0, js_p = 0;
    int err = 0;

    static const struct { unsigned long *dst; uint32_t pa, sz; } k_maps[7] = {
        { &g_top_va,     MT6893_TOPCKGEN_PHYS,  0x1000U },
        { &g_infra_va,   MT6893_INFRACFG_PHYS,  0x1000U },
        { &g_spm_va,     MT6893_SPM_PHYS,       0x1000U },
        { &g_apmixed_va, MT6893_APMIXED_PHYS,   0x1000U },
        { &g_spmi_va,    MT6893_PMIF_SPMI_PHYS, 0x1000U },
        { &g_mfgcfg_va,  MT6893_MFGCFG_PHYS,    0x1000U },
        { &g_mali_va,    MT6893_MALI_PHYS,      0x4000U },
    };
    for (unsigned i = 0; i < 7U; ++i) {
        if (!*k_maps[i].dst) *k_maps[i].dst = ml_io_map(k_maps[i].pa, k_maps[i].sz);
        if (!*k_maps[i].dst) { err = -1; goto out; }
    }

    err = gpu_rails_on(&vsram_mv, &vgpu_mv);
    if (err) goto out;

    err = gpu_top_mux_on(&clk_mhz);
    if (err) goto out;

    err = gpu_mtcmos_and_cg_on(&mfg_mask);
    if (err) goto out;

    gpu_id = rd32(g_mali_va + MALI_GPU_ID);
    if (gpu_id == 0U || gpu_id == 0xFFFFFFFFU) {
        err = -40;
        goto out;
    }

    as_p = rd32(g_mali_va + MALI_AS_PRESENT);
    js_p = rd32(g_mali_va + MALI_JS_PRESENT);
    sh_p = rd32(g_mali_va + MALI_SHADER_PRESENT_LO);
    ti_p = rd32(g_mali_va + MALI_TILER_PRESENT_LO);
    l2_p = rd32(g_mali_va + MALI_L2_PRESENT_LO);

    /* Soft reset + GIC SPI 362 (INTID 394) verification */
    wr32(g_mali_va + MALI_GPU_IRQ_MASK, 0U);
    wr32(g_mali_va + MALI_GPU_IRQ_CLEAR, 0xFFFFFFFFU);
    g_mali_irq_cnt = 0;

    int irq_reg_ok = (yukino_gic_register_spi(MT6893_MALI_GPU_INTID,
                                              mali_gpu_irq_handler,
                                              (void *)g_mali_va) == 0 &&
                      yukino_gic_enable_spi(MT6893_MALI_GPU_INTID, 1) == 0);

    wr32(g_mali_va + MALI_GPU_IRQ_MASK, MALI_IRQ_RESET_DONE);
    wr32(g_mali_va + MALI_GPU_COMMAND, MALI_CMD_SOFT_RESET);

    uint64_t t0 = cnt_now(), lim = us_to_ticks(50000U);
    int reset_done = 0;
    for (;;) {
        if (irq_reg_ok ? (g_mali_irq_cnt > 0U)
                       : !!(rd32(g_mali_va + MALI_GPU_IRQ_RAWSTAT) & MALI_IRQ_RESET_DONE)) {
            reset_done = 1;
            break;
        }
        if (cnt_now() - t0 >= lim) {
            if (rd32(g_mali_va + MALI_GPU_IRQ_RAWSTAT) & MALI_IRQ_RESET_DONE)
                reset_done = 1;
            break;
        }
        udelay_cnt(50U);
    }

    wr32(g_mali_va + MALI_GPU_IRQ_MASK, 0U);
    wr32(g_mali_va + MALI_GPU_IRQ_CLEAR, 0xFFFFFFFFU);
    if (irq_reg_ok)
        yukino_gic_mask_spi(MT6893_MALI_GPU_INTID);

    if (!reset_done)
        err = -41;

    /* Unlock Valhall v9 MALLOC_VERTEX IDVS + TTRX_2968_TTRX_3162 */
    if (!err) {
        wr32(g_mali_va + MALI_JM_CONFIG, (rd32(g_mali_va + MALI_JM_CONFIG) & ~(0x3FU << 16)) | (0xFU << 16));
        wr32(g_mali_va + MALI_SHADER_CONFIG, rd32(g_mali_va + MALI_SHADER_CONFIG) | (1U << 29));
    }

    static const uint16_t k_pw[3][2] = {
        { MALI_L2_PWRON_LO, MALI_L2_READY_LO },
        { MALI_TILER_PWRON_LO, MALI_TILER_READY_LO },
        { MALI_SHADER_PWRON_LO, MALI_SHADER_READY_LO },
    };
    uint32_t pm[3] = { l2_p, ti_p, sh_p };
    for (unsigned i = 0; !err && i < 3U; ++i)
        if (mali_pwron_wait(g_mali_va + k_pw[i][0], g_mali_va + k_pw[i][1], pm[i]))
            err = -42 - (int)i;

    l2_r = rd32(g_mali_va + MALI_L2_READY_LO);
    ti_r = rd32(g_mali_va + MALI_TILER_READY_LO);
    sh_r = rd32(g_mali_va + MALI_SHADER_READY_LO);

out:
    snprintf(g_gpu_cached, sizeof(g_gpu_cached),
        "st=%s err=%d id=0x%x sh=0x%x/0x%x l2=0x%x ti=0x%x as=0x%x js=0x%x irq=%u vgpu=%u vsram=%u clk=%u mfg=0x%x",
        (err == 0 && g_mali_irq_cnt > 0U) ? "ok" : "err",
        err, gpu_id, sh_p, sh_r, l2_r, ti_r, as_p, js_p,
        (unsigned)g_mali_irq_cnt, vgpu_mv, vsram_mv, clk_mhz, mfg_mask);
    g_mali_hw_info[0] = gpu_id; g_mali_hw_info[1] = sh_p; g_mali_hw_info[2] = l2_p;
    g_mali_hw_info[3] = ti_p;   g_mali_hw_info[4] = as_p; g_mali_hw_info[5] = js_p;
    g_mali_hw_info[6] = clk_mhz; g_mali_hw_info[7] = vgpu_mv; g_mali_hw_info[8] = vsram_mv;
    g_gpu_err = err;
    __atomic_store_n(&g_gpu_probed, 1, __ATOMIC_RELEASE);
    snprintf(buf, cap, "%s", g_gpu_cached);
}


static uint64_t g_l0[512] __attribute__((aligned(4096)));
static uint64_t g_l1[512] __attribute__((aligned(4096)));
static uint64_t g_l2[512] __attribute__((aligned(4096)));
static uint64_t g_l3[512] __attribute__((aligned(4096)));
static uint8_t  g_gpu_page[4096] __attribute__((aligned(4096)));

static volatile uint32_t g_mali_mmu_err_cnt;
static volatile uint32_t g_mali_mmu_fault;
static volatile uint32_t g_mali_as_fault[8];
static volatile uint64_t g_mali_as_faddr[8];
static volatile uint32_t g_mali_job_irq_cnt;
static volatile uint32_t g_mali_job_stat;
static volatile uint32_t g_mali_js_cnt[3];
static volatile uint32_t g_mali_js_stat[3];

static uint32_t ticks_to_us(uint64_t dt)
{
    uint64_t f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? (uint32_t)((dt * 1000000ULL) / f) : 0U;
}

static void dc_clean(const void *ptr, size_t len)
{
    uintptr_t a = (uintptr_t)ptr & ~63UL;
    uintptr_t e = ((uintptr_t)ptr + len + 63UL) & ~63UL;
    for (; a < e; a += 64UL)
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static void mali_mmu_irq_handler(unsigned int intid, void *ctx)
{
    (void)intid;
    unsigned long base = (unsigned long)ctx;
    uint32_t st = rd32(base + MALI_MMU_IRQ_STATUS);
    if (st) {
        g_mali_mmu_err_cnt++;
        uint32_t am = (st | (st >> 16)) & 0xFFU;
        for (uint32_t i = 0; i < 8U; ++i) {
            if (am & (1U << i)) {
                uint32_t fs = rd32(base + MALI_AS_REG(i, MALI_AS_FSTAT));
                uint64_t fa = (uint64_t)rd32(base + MALI_AS_REG(i, MALI_AS_FADDR_LO)) |
                              ((uint64_t)rd32(base + MALI_AS_REG(i, MALI_AS_FADDR_HI)) << 32);
                g_mali_as_fault[i] = fs ? fs : 1U;
                g_mali_as_faddr[i] = fa;
            }
        }
        g_mali_mmu_fault = g_mali_as_fault[0];
        wr32(base + MALI_MMU_IRQ_CLEAR, st);
    }
}

static void mali_job_irq_handler(unsigned int intid, void *ctx)
{
    (void)intid;
    unsigned long base = (unsigned long)ctx;
    uint32_t st = rd32(base + MALI_JOB_IRQ_STATUS);
    if (st) {
        wr32(base + MALI_JOB_IRQ_CLEAR, st);
        g_mali_job_stat |= st;
        g_mali_job_irq_cnt++;
        for (uint32_t js = 0; js < 3U; ++js) {
            uint32_t m = (1U << js) | (1U << (16U + js));
            if (st & m) {
                __atomic_or_fetch(&g_mali_js_stat[js], st & m, __ATOMIC_RELEASE);
                __atomic_add_fetch(&g_mali_js_cnt[js], 1U, __ATOMIC_RELEASE);
                thread_wakeup((event_t)&g_mali_js_cnt[js]);
            }
        }
    }
}

static volatile int g_mali_mmu_busy;
static volatile int g_mali_js_busy[3];

static __attribute__((noinline)) int mali_mmu_lock(uint32_t max_wait_us)
{
    uint64_t t0 = cnt_now(), lim = us_to_ticks(max_wait_us);
    for (;;) {
        if (!__atomic_exchange_n(&g_mali_mmu_busy, 1, __ATOMIC_ACQUIRE))
            return 0;
        if (!max_wait_us || (cnt_now() - t0) >= lim)
            return -2;
        udelay_cnt(10U);
    }
}

static inline void mali_mmu_unlock(void)
{
    __atomic_store_n(&g_mali_mmu_busy, 0, __ATOMIC_RELEASE);
}

static __attribute__((noinline)) void mali_sleep_event(const volatile void *ev, uint32_t want_nonzero)
{
    uint64_t dl = 0;
    clock_interval_to_deadline(2000U, 1000U, &dl);
    assert_wait_deadline((event_t)ev, THREAD_UNINT, dl);
    uint32_t v = __atomic_load_n((const volatile uint32_t *)ev, __ATOMIC_ACQUIRE);
    if (want_nonzero ? (v != 0U) : (v == 0U))
        clear_wait(current_thread(), THREAD_AWAKENED);
    else
        thread_block(THREAD_CONTINUE_NULL);
}

static __attribute__((noinline)) int mali_js_lock(uint32_t js_slot, uint32_t max_wait_us)
{
    uint64_t t0 = cnt_now(), lim = us_to_ticks(max_wait_us);
    unsigned spins = 0U;
    for (;;) {
        if (!__atomic_exchange_n(&g_mali_js_busy[js_slot], 1, __ATOMIC_ACQUIRE))
            return 0;
        if (!max_wait_us || (cnt_now() - t0) >= lim)
            return -2;
        if (spins < 4U || !ml_get_interrupts_enabled()) {
            ++spins;
            udelay_cnt(15U);
        } else {
            mali_sleep_event(&g_mali_js_busy[js_slot], 0U);
        }
    }
}

static __attribute__((noinline)) void mali_js_unlock(uint32_t js_slot)
{
    __atomic_store_n(&g_mali_js_busy[js_slot], 0, __ATOMIC_RELEASE);
    thread_wakeup((event_t)&g_mali_js_busy[js_slot]);
}

static int mali_as_wait_idle(uint32_t as_id)
{
    uint64_t t0 = cnt_now(), lim = us_to_ticks(50000U);
    for (;;) {
        if (!(rd32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_STAT)) & 1U))
            return 0;
        if (cnt_now() - t0 >= lim)
            return -50;
        udelay_cnt(20U);
    }
}


static volatile int g_gpu_fb_irq_init;
static volatile int g_gpu_fb_job_irq_ok;

static void mali_ensure_irqs(void)
{
    if (__atomic_load_n(&g_gpu_fb_irq_init, __ATOMIC_ACQUIRE))
        return;
    if (mali_mmu_lock(50000U) != 0)
        return;
    if (!__atomic_load_n(&g_gpu_fb_irq_init, __ATOMIC_ACQUIRE)) {
        wr32(g_mali_va + MALI_MMU_IRQ_MASK, 0U);
        wr32(g_mali_va + MALI_MMU_IRQ_CLEAR, 0xFFFFFFFFU);
        wr32(g_mali_va + MALI_JOB_IRQ_MASK, 0U);
        wr32(g_mali_va + MALI_JOB_IRQ_CLEAR, 0xFFFFFFFFU);
        (void)(yukino_gic_register_spi(MT6893_MALI_MMU_INTID,
                                       mali_mmu_irq_handler, (void *)g_mali_va) == 0 &&
               yukino_gic_enable_spi(MT6893_MALI_MMU_INTID, 1) == 0);
        int ok = (yukino_gic_register_spi(MT6893_MALI_JOB_INTID,
                                          mali_job_irq_handler,
                                          (void *)g_mali_va) == 0 &&
                  yukino_gic_enable_spi(MT6893_MALI_JOB_INTID, 1) == 0);
        g_gpu_fb_job_irq_ok = ok;
        wr32(g_mali_va + MALI_MMU_IRQ_MASK, 0xFFFFFFFFU);
        if (ok) wr32(g_mali_va + MALI_JOB_IRQ_MASK, 0x00070007U);
        __atomic_store_n(&g_gpu_fb_irq_init, 1, __ATOMIC_RELEASE);
    }
    mali_mmu_unlock();
}

static int mali_as_prog(uint32_t as_id, uint64_t pa_l0)
{
    int rc = mali_as_wait_idle(as_id);
    if (rc) return rc;
    if (pa_l0) {
        wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_TCFG_LO), 6U | (2U << 24) | (1U << 30));
        wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_TCFG_HI), 0U);
        wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_TT_LO), (uint32_t)(pa_l0 & 0xFFFFFFFFULL));
        wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_TT_HI), (uint32_t)(pa_l0 >> 32));
        wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_MA_LO), 0x888D8F88U);
        wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_MA_HI), 0x00004C8DU);
    }
    wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_CMD), 1U);
    return mali_as_wait_idle(as_id);
}

static int mali_as_flush_range(uint32_t as_id, uint32_t lock_lo)
{
    int rc = mali_as_wait_idle(as_id);
    if (rc) return rc;
    wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_LOCK_LO), lock_lo);
    wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_LOCK_HI), 0U);
    wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_CMD), 2U);
    rc = mali_as_wait_idle(as_id);
    if (rc) return rc;
    wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_CMD), 4U);
    return mali_as_wait_idle(as_id);
}

static volatile uint64_t g_mali_fence_seq;
static volatile uint64_t g_mali_js_fence[2];
static volatile uint32_t g_mali_js_as[2];
static volatile uint32_t g_mali_l2_inv_req;
static volatile int      g_mali_as_err[8];

void yukino_mali_mark_cpu_clean(void)
{
    __atomic_store_n(&g_mali_l2_inv_req, 1U, __ATOMIC_RELEASE);
}

static __attribute__((noinline)) uint64_t mali_js_kick_locked(uint32_t as_id, uint32_t js_slot,
                                                              uint64_t jc_va, uint32_t sf)
{
    mali_ensure_irqs();
    g_mali_as_fault[as_id] = 0U;
    g_mali_as_faddr[as_id] = 0ULL;
    __atomic_store_n(&g_mali_js_stat[js_slot], 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&g_mali_js_cnt[js_slot], 0U, __ATOMIC_RELEASE);
    wr32(g_mali_va + MALI_JOB_IRQ_CLEAR, (1U << js_slot) | (1U << (16U + js_slot)));

    uint32_t sh = rd32(g_mali_va + MALI_SHADER_READY_LO);
    wr32(g_mali_va + MALI_JS_REG(js_slot, MALI_JS_HEAD_LO), (uint32_t)jc_va);
    wr32(g_mali_va + MALI_JS_REG(js_slot, MALI_JS_HEAD_HI), (uint32_t)(jc_va >> 32));
    wr32(g_mali_va + MALI_JS_REG(js_slot, MALI_JS_AFF_LO),  sh ? sh : 1U);
    wr32(g_mali_va + MALI_JS_REG(js_slot, MALI_JS_AFF_HI),  0U);
    wr32(g_mali_va + MALI_JS_REG(js_slot, MALI_JS_CFG),
         (as_id & 0xFU) | (sf << 8) | (1U << 12) | (8U << 16));

    uint64_t t0 = cnt_now();
    wr32(g_mali_va + MALI_JS_REG(js_slot, MALI_JS_CMD_N), 1U);
    return t0;
}

static __attribute__((noinline)) int mali_js_reap_locked(uint32_t as_id, uint32_t js_slot,
                                                         uint64_t t0, uint32_t timeout_us,
                                                         uint32_t *out_js_st, uint32_t *out_us)
{
    const uint32_t js_mask = (1U << js_slot) | (1U << (16U + js_slot));
    uint64_t lim = us_to_ticks(timeout_us);
    int done = 0;
    unsigned spins = 0U;
    for (;;) {
        if (g_gpu_fb_job_irq_ok && __atomic_load_n(&g_mali_js_cnt[js_slot], __ATOMIC_ACQUIRE)) {
            done = 1;
            break;
        }
        int expired = (cnt_now() - t0 >= lim);
        if (!g_gpu_fb_job_irq_ok || expired) {
            uint32_t raw = rd32(g_mali_va + MALI_JOB_IRQ_RAWSTAT) & js_mask;
            if (raw) {
                wr32(g_mali_va + MALI_JOB_IRQ_CLEAR, raw);
                __atomic_or_fetch(&g_mali_js_stat[js_slot], raw, __ATOMIC_RELEASE);
                done = 1;
                break;
            }
            if (expired) break;
        }
        if (!g_gpu_fb_job_irq_ok || spins < 60U || !ml_get_interrupts_enabled()) {
            ++spins;
            udelay_cnt(5U);
        } else {
            mali_sleep_event(&g_mali_js_cnt[js_slot], 1U);
        }
    }
    if (out_us)    *out_us    = ticks_to_us(cnt_now() - t0);
    if (!done && as_id > 0U) {
        wr32(g_mali_va + MALI_JS_REG(js_slot, MALI_JS_CMD), 3U);
        udelay_cnt(200U);
    }
    if (out_js_st) *out_js_st = rd32(g_mali_va + MALI_JS_REG(js_slot, MALI_JS_ST));
    uint32_t ist = __atomic_load_n(&g_mali_js_stat[js_slot], __ATOMIC_ACQUIRE);
    if (!done) return -10;
    if (g_mali_as_fault[as_id]) return -11;
    if (ist & (1U << (16U + js_slot))) return -12;
    if (!(ist & (1U << js_slot))) return -13;
    return 0;
}

static void mali_setup_comp_job(uint32_t wg_sz, uint32_t wx, uint32_t wy,
                                uint32_t fau_cnt, uint32_t sp0, uint32_t sp1, uint32_t bin_va)
{
    uint32_t *jd = (uint32_t *)g_gpu_page;
    bzero(jd, 128U);
    jd[4] = (1U << 16) | (4U << 1) | 1U;
    jd[8] = wg_sz;
    jd[9] = (1U << 14) | 4U;
    jd[10] = wx; jd[11] = wy; jd[12] = 1U;
    jd[17] = fau_cnt;
    jd[26] = 0x1200U; jd[28] = 0x1280U; jd[30] = 0x1300U;
    uint32_t *sp = (uint32_t *)(g_gpu_page + 0x200U);
    sp[0] = sp0; sp[1] = sp1; sp[2] = bin_va; sp[3] = 0U;
    uint32_t *ls = (uint32_t *)(g_gpu_page + 0x280U);
    ls[0] = 0U; ls[1] = 31U;
}

static uint64_t g_gpu_code[512] __attribute__((aligned(4096)));
static volatile int g_gpu_blit_ready;

static int mali_init_blit_as0(void)
{
    if (g_gpu_blit_ready) return 0;
    if (!g_gpu_probed || !g_mali_va || g_gpu_err != 0) return -1;
    if (mali_js_lock(2U, 200000U) != 0) return -2;
    if (g_gpu_blit_ready) { mali_js_unlock(2U); return 0; }

    for (unsigned i = 0; i < 512U; ++i) g_l0[i] = g_l1[i] = g_l2[i] = g_l3[i] = 0ULL;
    bzero(g_gpu_page, sizeof(g_gpu_page));
    bzero(g_gpu_code, sizeof(g_gpu_code));

    static const uint64_t k_scale_shader[18] = {
        0x00a0c000000a863cULL, 0x00a0c100000a873dULL, 0x0091c80000000089ULL,
        0x00b4c00011c00800ULL, 0x00b4c10011c00801ULL, 0x00a0c100000a8401ULL,
        0x00a0c00000000001ULL, 0x01a3c20020270080ULL, 0x0060868218000002ULL,
        0x00a0c100000a853dULL, 0x00a0c00000003c01ULL, 0x01a3c40020270082ULL,
        0x0091c900000000c0ULL, 0x0800c00000000000ULL, 0x00b4c60111880906ULL,
        0x0061460218000004ULL, 0x0800c00000000000ULL, 0x7800c00000000000ULL,
    };
    static const uint64_t k_crop_shader[18] = {
        0x0091c80000000087ULL, 0x00b4c90111c0083cULL, 0x00a0ca00000a843dULL,
        0x00a0ca000000090aULL, 0x01a3c40020270a80ULL, 0x006080f838000004ULL,
        0x00a0ca00000a853dULL, 0x00a0ca000000090aULL, 0x01a3c60020270a82ULL,
        0x0091c800000000c0ULL, 0x0800c00000000000ULL, 0x00b4c00111860800ULL,
        0x00b4c10111860801ULL, 0x00b4c20111860802ULL, 0x00b4c30111860803ULL,
        0x0061400838000006ULL, 0x0800c00000000000ULL, 0x7800c00000000000ULL,
    };
    /* Phase M9-Perf: 4px/thread vectorized BGR10_XR -> BGRA8888 (STORE.i128, 106 insns at VA 0x2200) */
    static const uint64_t k_xr10_pro[11] = {
        0x0091ca0000000089ULL, 0x00a0c400000a873dULL, 0x00b4c40011c00a04ULL,
        0x00a0c400000a8404ULL, 0x01a3ce0020270480ULL, 0x0110d100000002c0ULL,
        0x00b4c50111c0113cULL, 0x00a0c600000a853dULL, 0x00a0c60000000506ULL,
        0x01a3cc0020270682ULL, 0x00a0d000000a8605ULL,
    };
    static const uint64_t k_xr10_ld[4] = {
        0x00a0d00000008610ULL, 0x00b4c40011c00a10ULL, 0x01a3d2002027040eULL,
        0x0060808218000012ULL,
    };
    static const uint64_t k_xr10_cst[5] = {
        0x0110c7000003ffc0ULL, 0x0091c800000000c0ULL, 0x0110c908140a01c0ULL,
        0x0110cb000000ffc0ULL, 0x0800c00000000000ULL,
    };
    static const uint64_t k_xr10_dec[18] = {
        0x00b4c40010070800ULL, 0x00b4c50014070900ULL, 0x00b4c60018070900ULL,
        0x0110c4fffffe8104ULL, 0x0158c40404c0c004ULL, 0x00b4c40011c00904ULL,
        0x0150c4040b040b04ULL, 0x0110c5fffffe8105ULL, 0x0158c50405c0c005ULL,
        0x00b4c50011c00905ULL, 0x0150c5040b050b05ULL, 0x0110c6fffffe8106ULL,
        0x0158c60406c0c006ULL, 0x00b4c60011c00906ULL, 0x0150c6040b060b06ULL,
        0x00b4c00111880804ULL, 0x00b4c0011d000905ULL, 0x00b4c00111000a06ULL,
    };
    static const uint64_t k_xr10_epi[3] = {
        0x006140083800000cULL, 0x0800c00000000000ULL, 0x7800c00000000000ULL,
    };
    memcpy(g_gpu_code, k_scale_shader, sizeof(k_scale_shader));
    memcpy(g_gpu_code + 32, k_crop_shader, sizeof(k_crop_shader));
    uint64_t *xc = g_gpu_code + 64;
    memcpy(xc, k_xr10_pro, sizeof(k_xr10_pro)); xc += 11;
    for (unsigned p = 0; p < 4U; ++p) {
        if (p) *xc++ = k_xr10_ld[0];
        *xc++ = k_xr10_ld[1];
        *xc++ = k_xr10_ld[2];
        *xc++ = k_xr10_ld[3] | ((uint64_t)p << 40);
    }
    memcpy(xc, k_xr10_cst, sizeof(k_xr10_cst)); xc += 5;
    for (unsigned p = 0; p < 4U; ++p) {
        for (unsigned k = 0; k < 18U; ++k) {
            uint64_t w = k_xr10_dec[k];
            if (k < 3U) w |= (uint64_t)p;
            else if (k == 15U) w |= ((uint64_t)p << 40);
            else if (k >= 16U) w |= ((uint64_t)p << 40) | ((uint64_t)p << 16);
            *xc++ = w;
        }
    }
    memcpy(xc, k_xr10_epi, sizeof(k_xr10_epi));

    uint64_t pa_l0 = kvtophys((unsigned long)g_l0);
    uint64_t pa_l1 = kvtophys((unsigned long)g_l1);
    uint64_t pa_l2 = kvtophys((unsigned long)g_l2);
    uint64_t pa_l3 = kvtophys((unsigned long)g_l3);
    uint64_t pa_pg = kvtophys((unsigned long)g_gpu_page);
    uint64_t pa_cd = kvtophys((unsigned long)g_gpu_code);
    int err = -52;
    if (pa_l0 && pa_l1 && pa_l2 && pa_l3 && pa_pg && pa_cd) {
        g_l0[0] = pa_l1 | (1ULL << 10) | 3ULL;
        g_l1[0] = pa_l2 | (1ULL << 10) | 3ULL;
        g_l2[0] = pa_l3 | (1ULL << 10) | 3ULL;
        g_l3[1] = pa_pg | (5ULL << 2) | (1ULL << 6) | (1ULL << 10) | 3ULL;
        g_l3[2] = pa_cd | (5ULL << 2) | (1ULL << 6) | (1ULL << 10) | 3ULL;
        dc_clean(g_l0, sizeof(g_l0));
        dc_clean(g_l1, sizeof(g_l1));
        dc_clean(g_l2, sizeof(g_l2));
        dc_clean(g_l3, sizeof(g_l3));
        dc_clean(g_gpu_code, sizeof(g_gpu_code));
        if (mali_mmu_lock(50000U) == 0) {
            err = mali_as_prog(0U, pa_l0);
            mali_mmu_unlock();
        } else {
            err = -2;
        }
        if (!err) {
            wr32(g_mali_va + MALI_GPU_COMMAND, MALI_CMD_CYCLE_CNT_ON);
            g_gpu_blit_ready = 1;
        }
    }
    mali_js_unlock(2U);
    return err;
}

/* Phase 3A-2: Real-time Mali-G77 2D Scale/Blit kernel API for AppleCLCD::present()
 * Static 4KB-aligned AS0 L3 page tables (72 KiB BSS, zero dynamic allocation):
 *   FB0_VA = 0x01000000 -> g_l2[ 8..12] (5 L3 tables = 10 MiB, 2560 pages >= 2550)
 *   FB1_VA = 0x02000000 -> g_l2[16..20] (5 L3 tables = 10 MiB, 2560 pages >= 2550)
 *   SRC_VA = 0x03000000 -> g_l2[24..31] (8 L3 tables = 16 MiB, 4096 pages)
 * TLB/L2 PT flush: AS0_LOCKADDR(0x00000019 = 64 MiB @ 0) + AS_COMMAND_LOCK(2) +
 *   AS_COMMAND_FLUSH_PT(4) (mali_kbase_mmu_hw_direct.c L46-86, L179-214; regmap.h L206-208, L339-343). */
#define MALI_FB0_VA     0x01000000ULL
#define MALI_FB1_VA     0x02000000ULL
#define MALI_SRC_VA     0x03000000ULL
/* ATTR_IDX=2 -> AS_MEMATTR_WRITE_ALLOC (0x8D in AS0_MEMATTR_LO); L2 flushed via JS1_CFG_NEXT */
#define MALI_ATE_RW_NX  ((1ULL << 54) | (2ULL << 2) | (1ULL << 6) | (1ULL << 10) | 3ULL)
#define MALI_PTE_L2     ((1ULL << 10) | 3ULL)

static uint64_t g_l3_fb0[5][512] __attribute__((aligned(4096)));
static uint64_t g_l3_fb1[5][512] __attribute__((aligned(4096)));
static uint64_t g_l3_src[8][512] __attribute__((aligned(4096)));

static volatile int      g_gpu_fb_tripped;

static uint64_t          g_fb_mapped_phys[2];
static uint32_t          g_src_cache_id;
static uintptr_t         g_src_cache_base;
static uint32_t          g_src_cache_pages;
static uint32_t          g_gpu_fb_cons_fail;
static uint64_t          g_gpu_fb_frames;
static uint64_t          g_gpu_fb_us_sum;
static uint32_t          g_gpu_fb_fail;


static int mali_as0_flush_pt(void)
{
    if (mali_mmu_lock(50000U) != 0) return -2;
    int rc = mali_as_flush_range(0U, 0x00000019U);
    mali_mmu_unlock();
    return rc;
}

static int mali_map_fb_slot(int slot, uint64_t dst_phys, uint32_t fb_pages)
{
    uint64_t (*l3)[512] = slot ? g_l3_fb1 : g_l3_fb0;
    unsigned l2_base = slot ? 16U : 8U;
    unsigned n_l3 = (fb_pages + 511U) >> 9;
    if (n_l3 > 5U) return -6;

    for (unsigned t = 0; t < n_l3; ++t) {
        uint64_t pa_t = kvtophys((unsigned long)l3[t]);
        if (!pa_t || (pa_t & 0xFFFULL)) return -7;
        g_l2[l2_base + t] = pa_t | MALI_PTE_L2;
        for (unsigned e = 0; e < 512U; ++e) {
            uint32_t idx = (t << 9) + e;
            l3[t][e] = (idx < fb_pages)
                ? ((dst_phys + ((uint64_t)idx << 12)) | MALI_ATE_RW_NX)
                : 0ULL;
        }
        dc_clean(l3[t], 4096U);
    }
    dc_clean(g_l2, sizeof(g_l2));
    g_fb_mapped_phys[slot] = dst_phys;
    return 0;
}

uint32_t yukino_gpu_blit_fail_count(void)
{
    return g_gpu_fb_fail;
}

static volatile uint32_t g_mali_as_mask;

__attribute__((minsize)) int yukino_gpu_blit_fb(uint64_t dst_phys, uint32_t dst_w, uint32_t dst_h, uint32_t dst_bpr,
                       uintptr_t src_va, uint32_t src_alloc_sz, uint32_t src_bpr,
                       uint32_t sx0, uint32_t sy0, uint32_t step_x, uint32_t step_y,
                       uint32_t src_id, uint32_t *out_gpu_us, uint32_t *out_dc_us, int is_xr10)
{
    if (!g_mali_va || g_gpu_fb_tripped)
        return -1;
    if (__atomic_load_n(&g_mali_sleeping, __ATOMIC_ACQUIRE))
        yukino_mali_set_power(1);
    if (!g_gpu_blit_ready && mali_init_blit_as0() != 0)
        return -1;
    if (dst_w != 1080U || dst_h != 2400U || (dst_bpr & 3U) || (is_xr10 && (dst_bpr & 15U)) || (src_bpr & 3U) ||
        dst_bpr < dst_w * 4U || (dst_phys & 0xFFFULL) || !src_va || !src_alloc_sz)
        return -3;

    uint64_t fb_bytes = (uint64_t)dst_bpr * (uint64_t)dst_h;
    uint32_t fb_pages = (uint32_t)((fb_bytes + 4095ULL) >> 12);
    if (!fb_pages || fb_pages > 2560U)
        return -3;

    /* Strict source bounds check to prevent GPU MMU fault */
    uint64_t max_sy = (uint64_t)sy0 + (((uint64_t)(dst_h - 1U) * (uint64_t)step_y) >> 16);
    uint64_t max_sx = (uint64_t)sx0 + (((uint64_t)(dst_w - 1U) * (uint64_t)step_x) >> 16);
    uint64_t max_off = max_sy * (uint64_t)src_bpr + (max_sx + 1ULL) * 4ULL;
    if (max_off > (uint64_t)src_alloc_sz)
        return -4;

    uint32_t src_off = (uint32_t)(src_va & 0xFFFUL);
    uintptr_t src_base = src_va & ~0xFFFUL;
    uint32_t map_pages = (uint32_t)(((uint64_t)src_off + max_off + 4095ULL) >> 12);
    if (!map_pages || map_pages > 4096U)
        return -5;

    if (mali_js_lock(2U, 15000U) != 0)
        return -2;

    int err = 0;
    int pt_dirty = 0;

    int fb_slot = -1;
    if (g_fb_mapped_phys[0] == dst_phys) fb_slot = 0;
    else if (g_fb_mapped_phys[1] == dst_phys) fb_slot = 1;
    else if (g_fb_mapped_phys[0] == 0ULL) fb_slot = 0;
    else if (g_fb_mapped_phys[1] == 0ULL) fb_slot = 1;
    else fb_slot = (dst_phys == 0x78E0C000ULL) ? 0 : 1;

    if (g_fb_mapped_phys[fb_slot] != dst_phys) {
        err = mali_map_fb_slot(fb_slot, dst_phys, fb_pages);
        if (err) goto done;
        pt_dirty = 1;
    }

    /* Map/cache SRC_VA (16KB XNU page batching: 1 kvtophys per 4x4KB sub-pages) */
    if (g_src_cache_id != src_id || g_src_cache_base != src_base ||
        g_src_cache_pages < map_pages) {
        unsigned n_l3 = (map_pages + 511U) >> 9;
        uint64_t cur_pa = 0ULL;
        for (unsigned p = 0; p < map_pages; ++p) {
            uintptr_t va = src_base + ((uintptr_t)p << 12);
            if (p == 0U || ((va & 0x3FFFUL) == 0UL)) {
                cur_pa = kvtophys((unsigned long)va);
                if (!cur_pa || (cur_pa & 0xFFFULL)) {
                    g_src_cache_id = 0U;
                    err = -8;
                    goto done;
                }
            } else {
                cur_pa += 4096ULL;
            }
            g_l3_src[p >> 9][p & 511U] = cur_pa | MALI_ATE_RW_NX;
        }
        for (unsigned t = 0; t < n_l3; ++t) {
            uint64_t pa_t = kvtophys((unsigned long)g_l3_src[t]);
            if (!pa_t || (pa_t & 0xFFFULL)) {
                g_src_cache_id = 0U;
                err = -9;
                goto done;
            }
            g_l2[24U + t] = pa_t | MALI_PTE_L2;
            dc_clean(g_l3_src[t], 4096U);
        }
        dc_clean(g_l2, sizeof(g_l2));
        g_src_cache_id = src_id;
        g_src_cache_base = src_base;
        g_src_cache_pages = map_pages;
        pt_dirty = 1;
    }

    uint64_t min_off = (uint64_t)sy0 * (uint64_t)src_bpr;
    uint32_t dc_us = 0U;
    if (!(is_xr10 && (__atomic_load_n(&g_mali_as_mask, __ATOMIC_ACQUIRE) & ~1U))) {
        uint64_t t_dc0 = cnt_now();
        dc_clean((const void *)(src_va + min_off), (size_t)(max_off - min_off));
        dc_us = ticks_to_us(cnt_now() - t_dc0);
    }

    mali_ensure_irqs();

    if (pt_dirty) {
        err = mali_as0_flush_pt();
        if (err) goto hw_fail;
    }

    int use_128 = (!is_xr10 && step_x == 0x10000U && step_y == 0x10000U);
    int use_4px = (is_xr10 || use_128);

    mali_setup_comp_job(use_4px ? ((7U << 10) | 8U) : ((7U << 10) | 7U),
                        use_4px ? 30U : (dst_w >> 3), dst_h >> 3,
                        use_128 ? 4U : 5U, (1U << 4) | 8U, (1U << 12) | (1U << 13),
                        is_xr10 ? 0x2200U : (use_128 ? 0x2100U : 0x2000U));
    uint64_t *fau = (uint64_t *)(g_gpu_page + 0x300U);
    fau[0] = MALI_SRC_VA + (uint64_t)src_off +
             (uint64_t)sy0 * (uint64_t)src_bpr + (uint64_t)sx0 * 4ULL;
    fau[1] = fb_slot ? MALI_FB1_VA : MALI_FB0_VA;
    fau[2] = ((uint64_t)(dst_bpr >> 2) << 32) | (uint64_t)(src_bpr >> 2);
    if (use_128) {
        fau[3] = ((uint64_t)2ULL << 32) | 0xFF000000ULL;
    } else {
        fau[3] = ((uint64_t)step_y << 32) | (uint64_t)step_x;
        fau[4] = ((uint64_t)16ULL << 32) | 0xFF000000ULL;
    }
    dc_clean(g_gpu_page, 0x340U);

    uint32_t gpu_us = 0;
    err = mali_js_reap_locked(0U, 2U, mali_js_kick_locked(0U, 2U, 0x1000ULL, 3U), 30000U, NULL, &gpu_us);

    if (err) {
hw_fail:
        g_gpu_fb_fail++;
        if (++g_gpu_fb_cons_fail >= 3U)
            g_gpu_fb_tripped = 1;
    } else {
        g_gpu_fb_cons_fail = 0U;
        g_gpu_fb_frames++;
        g_gpu_fb_us_sum += gpu_us;
        if (out_gpu_us) *out_gpu_us = gpu_us;
        if (out_dc_us)  *out_dc_us  = dc_us;
    }

done:
    mali_js_unlock(2U);
    return err;
}

/* Phase 3B-1: Multi-AS (AS1..AS7) & Multi-JS (JS0..JS2) backend for YukinoMaliUserClient */
static volatile uint32_t g_mali_as_mask = 1U; /* bit0 permanently reserved for AS0 (AppleCLCD) */

void yukino_mali_dc_clean(const void *ptr, size_t len) { dc_clean(ptr, len); }

int yukino_mali_as_alloc(void)
{
    if (!__atomic_load_n(&g_gpu_probed, __ATOMIC_ACQUIRE)) {
        if (mali_mmu_lock(500000U) == 0) {
            if (!__atomic_load_n(&g_gpu_probed, __ATOMIC_ACQUIRE)) {
                static char sink[1];
                yukino_chopin_gpu_diag(sink, sizeof(sink));
            }
            mali_mmu_unlock();
        }
    }
    if (!__atomic_load_n(&g_gpu_probed, __ATOMIC_ACQUIRE) || g_gpu_err != 0 || !g_mali_va)
        return -1;
    for (;;) {
        uint32_t cur = __atomic_load_n(&g_mali_as_mask, __ATOMIC_ACQUIRE);
        uint32_t free_bits = (~cur) & 0xFEU; /* AS1..AS7 only; AS0 never allocated */
        if (!free_bits) return -1;
        uint32_t id = (uint32_t)__builtin_ctz(free_bits);
        if (__atomic_compare_exchange_n(&g_mali_as_mask, &cur, cur | (1U << id),
                                        0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            return (int)id;
    }
}

int yukino_mali_as_setup(uint32_t as_id, uint64_t pa_l0)
{
    if (!g_mali_va || as_id < 1U || as_id > 7U || !pa_l0 || (pa_l0 & 0xFFFULL))
        return -1;
    if (mali_mmu_lock(50000U) != 0) return -2;
    int rc = mali_as_prog(as_id, pa_l0);
    mali_mmu_unlock();
    return rc;
}

struct yukino_mali_fault { uint32_t jst, mf; uint64_t fa; };

static __attribute__((noinline)) int mali_js_drain_locked(uint32_t js_slot, uint32_t as_want,
                                uint32_t timeout_us, struct yukino_mali_fault *fl)
{
    if (!g_mali_js_fence[js_slot]) return 0;
    uint32_t pas = g_mali_js_as[js_slot], jst = 0;
    int rc = mali_js_reap_locked(pas, js_slot, cnt_now(), timeout_us ? timeout_us : 500000U, &jst, NULL);
    g_mali_js_as[js_slot] = 0U;
    __atomic_store_n(&g_mali_js_fence[js_slot], 0ULL, __ATOMIC_RELEASE);
    if (rc != 0) {
        if (pas != as_want) {
            __atomic_store_n(&g_mali_as_err[pas], rc, __ATOMIC_RELEASE);
            return 0;
        }
        if (fl) { fl->jst = jst; fl->mf = g_mali_as_fault[pas]; fl->fa = g_mali_as_faddr[pas]; }
    }
    return rc;
}

int yukino_mali_wait_fence(uint32_t as_id, uint64_t fence, uint32_t timeout_us,
                           struct yukino_mali_fault *fl)
{
    if (!fence || as_id < 1U || as_id > 7U) return 0;
    for (uint32_t js = 0U; js < 2U; ++js) {
        uint64_t af = __atomic_load_n(&g_mali_js_fence[js], __ATOMIC_ACQUIRE);
        if (af && af <= fence && __atomic_load_n(&g_mali_js_as[js], __ATOMIC_ACQUIRE) == as_id) {
            if (mali_js_lock(js, 100000U) != 0) return -2;
            int rc = mali_js_drain_locked(js, as_id, timeout_us, fl);
            mali_js_unlock(js);
            if (rc != 0) return rc;
        }
    }
    int prev = __atomic_exchange_n(&g_mali_as_err[as_id], 0, __ATOMIC_ACQ_REL);
    if (prev != 0 && fl) { fl->mf = g_mali_as_fault[as_id]; fl->fa = g_mali_as_faddr[as_id]; }
    return prev;
}

int yukino_mali_as_flush(uint32_t as_id)
{
    if (!g_mali_va || as_id < 1U || as_id > 7U) return -1;
    (void)yukino_mali_wait_fence(as_id, ~0ULL, 500000U, NULL);
    if (mali_mmu_lock(50000U) != 0) return -2;
    int rc = mali_as_flush_range(as_id, 0x0000001FU);
    mali_mmu_unlock();
    return rc;
}

void yukino_mali_as_free(uint32_t as_id)
{
    if (as_id < 1U || as_id > 7U) return;
    (void)yukino_mali_wait_fence(as_id, ~0ULL, 500000U, NULL);
    g_mali_as_err[as_id] = 0;
    if (g_mali_va && mali_mmu_lock(50000U) == 0) {
        if (mali_as_wait_idle(as_id) == 0) {
            wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_TCFG_LO), 1U); /* UNMAPPED */
            wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_TCFG_HI), 0U);
            wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_TT_LO), 0U);
            wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_TT_HI), 0U);
            wr32(g_mali_va + MALI_AS_REG(as_id, MALI_AS_CMD), 1U);
            (void)mali_as_wait_idle(as_id);
        }
        mali_mmu_unlock();
    }
    __atomic_and_fetch(&g_mali_as_mask, ~(1U << as_id), __ATOMIC_RELEASE);
}

int yukino_mali_submit(uint32_t as_id, uint32_t js_slot, uint64_t jc_va,
                       uint64_t wait_fence, uint32_t timeout_us,
                       uint64_t *out_fence, struct yukino_mali_fault *fl)
{
    if (!g_gpu_probed || g_gpu_err != 0 || !g_mali_va ||
        as_id < 1U || as_id > 7U || js_slot > 1U || !jc_va || !out_fence)
        return -1;
    if (__atomic_load_n(&g_mali_sleeping, __ATOMIC_ACQUIRE))
        yukino_mali_set_power(1);
    int was_idle = (__atomic_load_n(&g_mali_js_fence[0], __ATOMIC_ACQUIRE) == 0ULL &&
                    __atomic_load_n(&g_mali_js_fence[1], __ATOMIC_ACQUIRE) == 0ULL);
    if (wait_fence) {
        int rc = yukino_mali_wait_fence(as_id, wait_fence, timeout_us, fl);
        if (rc != 0) return rc;
    }
    if (mali_js_lock(js_slot, 100000U) != 0) return -2;
    int rc = mali_js_drain_locked(js_slot, as_id, timeout_us, fl);
    if (rc != 0) { mali_js_unlock(js_slot); return rc; }
    uint32_t sf = (was_idle || !wait_fence || __atomic_exchange_n(&g_mali_l2_inv_req, 0U, __ATOMIC_ACQ_REL)) ? 3U : 0U;
    uint64_t fence = __atomic_add_fetch(&g_mali_fence_seq, 1ULL, __ATOMIC_ACQ_REL);
    (void)mali_js_kick_locked(as_id, js_slot, jc_va, sf);
    g_mali_js_as[js_slot] = as_id;
    __atomic_store_n(&g_mali_js_fence[js_slot], fence, __ATOMIC_RELEASE);
    mali_js_unlock(js_slot);
    *out_fence = fence;
    return 0;
}

/* Phase M3: Read real Mali-G77 MC9 MMIO hardware registers for NativeMali ABI v2 */
struct yukino_mali_hw_info {
    uint32_t gpu_id, l2_features, core_features, tiler_features;
    uint32_t mem_features, mmu_features, as_present, js_present, afbc_features;
    uint32_t thread_max_threads, thread_max_workgroup_size, thread_max_barrier_size;
    uint32_t thread_features, thread_tls_alloc;
    uint32_t texture_features[4], js_features[3];
    uint64_t shader_present, tiler_present, l2_present;
};

int yukino_mali_read_hw_info(struct yukino_mali_hw_info *out)
{
    if (!out) return -1;
    bzero(out, sizeof(*out));
    if (chopin_is_qemu) return -1;
    if (!g_gpu_probed) {
        char tmp[16];
        yukino_chopin_gpu_diag(tmp, sizeof(tmp));
    }
    if (!g_mali_va || g_gpu_err != 0) return -1;
    static const uint16_t k_r32[21] = {
        0x000U, 0x004U, 0x008U, 0x00CU, 0x010U, 0x014U, 0x018U, 0x01CU,
        0x04CU, 0x0A0U, 0x0A4U, 0x0A8U, 0x0ACU, 0x310U,
        0x0B0U, 0x0B4U, 0x0B8U, 0x0BCU, 0x0C0U, 0x0C4U, 0x0C8U
    };
    uint32_t *u = &out->gpu_id;
    for (unsigned i = 0; i < 21U; ++i)
        u[i] = rd32(g_mali_va + k_r32[i]);
    uint64_t *p64 = &out->shader_present;
    for (unsigned i = 0; i < 3U; ++i) {
        uint32_t off = 0x100U + (i << 4);
        p64[i] = (uint64_t)rd32(g_mali_va + off) | ((uint64_t)rd32(g_mali_va + off + 4U) << 32);
    }
    return 0;
}

static int mali_pm_lock_acquire(uint32_t timeout_us)
{
    uint64_t t0 = cnt_now(), lim = us_to_ticks(timeout_us);
    while (__atomic_exchange_n(&g_mali_pm_lock, 1, __ATOMIC_ACQ_REL) != 0) {
        if (cnt_now() - t0 >= lim) return -1;
        udelay_cnt(50U);
    }
    return 0;
}

static void mali_pm_lock_release(void)
{
    __atomic_store_n(&g_mali_pm_lock, 0, __ATOMIC_RELEASE);
}

void yukino_mali_set_power(int on)
{
    if (chopin_is_qemu || !__atomic_load_n(&g_gpu_probed, __ATOMIC_ACQUIRE) ||
        g_gpu_err != 0 || !g_mali_va || !g_top_va || !g_apmixed_va)
        return;
    if (on) {
        if (!__atomic_load_n(&g_mali_sleeping, __ATOMIC_ACQUIRE)) return;
        if (mali_pm_lock_acquire(200000U) != 0) return;
        if (__atomic_load_n(&g_mali_sleeping, __ATOMIC_ACQUIRE)) {
            unsigned clk_mhz = 0;
            gpu_vgpu_set_sel(VGPU_750MV_SEL);
            udelay_cnt(100U);
            (void)gpu_top_mux_on(&clk_mhz);
            (void)mali_pwron_wait(g_mali_va + MALI_L2_PWRON_LO, g_mali_va + MALI_L2_READY_LO, g_mali_hw_info[2]);
            (void)mali_pwron_wait(g_mali_va + MALI_TILER_PWRON_LO, g_mali_va + MALI_TILER_READY_LO, g_mali_hw_info[3]);
            (void)mali_pwron_wait(g_mali_va + MALI_SHADER_PWRON_LO, g_mali_va + MALI_SHADER_READY_LO, g_mali_hw_info[1]);
            __atomic_store_n(&g_mali_l2_inv_req, 1U, __ATOMIC_RELEASE);
            __atomic_store_n(&g_mali_sleeping, 0, __ATOMIC_RELEASE);
            printf("YN:gpu wake clk=%u sh=%x l2=%x ti=%x\n", clk_mhz,
                   rd32(g_mali_va + MALI_SHADER_READY_LO),
                   rd32(g_mali_va + MALI_L2_READY_LO),
                   rd32(g_mali_va + MALI_TILER_READY_LO));
        }
        mali_pm_lock_release();
        return;
    }
    if (__atomic_load_n(&g_mali_sleeping, __ATOMIC_ACQUIRE)) return;
    if (mali_pm_lock_acquire(200000U) != 0) return;
    if (!__atomic_load_n(&g_mali_sleeping, __ATOMIC_ACQUIRE)) {
        if (mali_js_lock(0U, 100000U) == 0) {
            if (mali_js_lock(1U, 100000U) == 0) {
                if (mali_js_lock(2U, 100000U) == 0) {
                    (void)mali_js_drain_locked(0U, 0U, 200000U, NULL);
                    (void)mali_js_drain_locked(1U, 0U, 200000U, NULL);
                    (void)mali_pwroff_wait(g_mali_va + MALI_SHADER_PWROFF_LO, g_mali_va + MALI_SHADER_READY_LO, g_mali_hw_info[1]);
                    (void)mali_pwroff_wait(g_mali_va + MALI_TILER_PWROFF_LO, g_mali_va + MALI_TILER_READY_LO, g_mali_hw_info[3]);
                    (void)mali_pwroff_wait(g_mali_va + MALI_L2_PWROFF_LO, g_mali_va + MALI_L2_READY_LO, g_mali_hw_info[2]);
                    gpu_top_mux_switch(TOP_MUX_MFG_PARENT_SAFE);
                    wr32(g_apmixed_va + MFGPLL_CON0, rd32(g_apmixed_va + MFGPLL_CON0) & ~1U);
                    udelay_cnt(5U);
                    wr32(g_apmixed_va + MFGPLL_CON3, rd32(g_apmixed_va + MFGPLL_CON3) | 2U);
                    wr32(g_apmixed_va + MFGPLL_CON3, rd32(g_apmixed_va + MFGPLL_CON3) & ~1U);
                    gpu_vgpu_set_sel(VGPU_IDLE_600MV_SEL);
                    __atomic_store_n(&g_mali_sleeping, 1, __ATOMIC_RELEASE);
                    printf("YN:gpu sleep sh=%x l2=%x ti=%x\n",
                           rd32(g_mali_va + MALI_SHADER_READY_LO),
                           rd32(g_mali_va + MALI_L2_READY_LO),
                           rd32(g_mali_va + MALI_TILER_READY_LO));
                    mali_js_unlock(2U);
                }
                mali_js_unlock(1U);
            }
            mali_js_unlock(0U);
        }
    }
    mali_pm_lock_release();
}


/* MT6893 4-Tier Dynamic CPU DVFS + Thermal Control */
#define APMIXED_ARMPLL_LL_CON1   0x20CU
#define APMIXED_ARMPLL_BL0_CON1  0x21CU
#define APMIXED_ARMPLL_BL1_CON1  0x22CU
#define APMIXED_ARMPLL_BL2_CON1  0x23CU
#define APMIXED_ARMPLL_BL3_CON1  0x24CU
#define APMIXED_CCIPLL_CON1      0x25CU
#define MT6315_VPROC1_SLAVE      6U
#define MT6315_VPROC1_ELR        0x1449U
#define MT6315_VPROC1_DBG0       0x1499U
#define MT6315_VPROC1_DBG4       0x149DU
#define MT6315_VPROC2_SLAVE      7U
#define MT6315_VPROC2_ELR        0x144DU
#define MT6315_VPROC2_DBG0       0x1599U
#define MT6315_VPROC2_DBG4       0x159DU
#define MT6359_VSRAM_PROC1_ELR   0x1B44U
#define MT6359_VSRAM_PROC1_MON   0x1E8CU
#define MT6359_VSRAM_PROC1_VOSEL 0x1E90U
#define MT6359_VSRAM_PROC1_TRK0  0x1EA2U
#define MT6359_VSRAM_PROC2_ELR   0x1B46U
#define MT6359_VSRAM_PROC2_MON   0x1EACU
#define MT6359_VSRAM_PROC2_VOSEL 0x1EB0U
#define MT6359_VSRAM_PROC2_TRK0  0x1EC2U

struct cpu_opp_tier {
    uint32_t bl_dds, bl_pd, ll_dds, ll_pd, cci_dds, cci_pd;
    uint8_t  v1, s1, v2, s2;
    uint16_t bl_mhz, ll_mhz;
};
static const struct cpu_opp_tier g_cpu_tiers[4] = {
    { 0x1C0000U, 2U, 0x140000U, 2U, 0x140000U, 2U, 0x6EU, 46U, 0x6EU, 46U,  728U,  520U },
    { 0x180000U, 1U, 0x130000U, 1U, 0x1C0000U, 2U, 0x7AU, 58U, 0x7AU, 58U, 1248U,  988U },
    { 0x1B0000U, 1U, 0x170000U, 1U, 0x120000U, 1U, 0x80U, 64U, 0x80U, 64U, 1404U, 1196U },
    { 0x152761U, 0U, 0x0F8000U, 0U, 0x170000U, 1U, 0x9BU, 91U, 0x90U, 80U, 2200U, 1612U },
};
static volatile uint64_t g_cpu_boost_until;
static volatile int g_cpu_last_disp_off;
static volatile int g_cpu_last_temp = 350;
static int g_cpu_tier_cur = -1, g_cpu_thermal_active, g_cpu_init_logged;

static int spmi_rd8_safe(uint8_t sl, uint16_t rg, uint8_t *v) {
    spmi_lock_acq(); int rc = spmi_read8(g_spmi_va, sl, rg, v); spmi_lock_rel(); return rc;
}
static int spmi_wr8_safe(uint8_t sl, uint16_t rg, uint8_t v) {
    spmi_lock_acq(); int rc = spmi_write8(g_spmi_va, sl, rg, v); spmi_lock_rel(); return rc;
}
static uint32_t pll_con1_to_mhz(uint32_t c1) {
    return (uint32_t)(((uint64_t)(c1 & 0x3FFFFFU) * 26ULL) >> (14U + ((c1 >> 24) & 7U)));
}
static void cpu_pll_set(uint32_t off, uint32_t dds, uint32_t pd) {
    uint32_t c1 = rd32(g_apmixed_va + off), cur_pd = (c1 >> 24) & 7U;
    if (pd > cur_pd) { c1 = (c1 & ~(7U << 24)) | (pd << 24); wr32(g_apmixed_va + off, c1); udelay_cnt(5U); }
    c1 = (c1 & ~0x3FFFFFU) | (dds & 0x3FFFFFU) | (1U << 31);
    wr32(g_apmixed_va + off, c1); udelay_cnt(30U);
    if (pd < cur_pd) { c1 = (c1 & ~(7U << 24)) | (pd << 24); wr32(g_apmixed_va + off, c1); udelay_cnt(5U); }
}
static void cpu_set_all_plls(const struct cpu_opp_tier *t) {
    cpu_pll_set(APMIXED_ARMPLL_BL0_CON1, t->bl_dds, t->bl_pd);
    cpu_pll_set(APMIXED_ARMPLL_BL1_CON1, t->bl_dds, t->bl_pd);
    cpu_pll_set(APMIXED_ARMPLL_BL2_CON1, t->bl_dds, t->bl_pd);
    cpu_pll_set(APMIXED_ARMPLL_BL3_CON1, t->bl_dds, t->bl_pd);
    cpu_pll_set(APMIXED_ARMPLL_LL_CON1,  t->ll_dds, t->ll_pd);
    cpu_pll_set(APMIXED_CCIPLL_CON1,     t->cci_dds, t->cci_pd);
}
static int cpu_rail_ramp(uint8_t sl, uint16_t ve, uint16_t vd0, uint16_t vd4,
                         uint16_t se, uint16_t sm, uint16_t sv, uint16_t st,
                         uint8_t tv, uint8_t ts, int dir_only) {
    uint8_t ven = 0, cv = 0; uint16_t smv = 0, stv = 0, srb = 0;
    if (spmi_rd8_safe(sl, vd4, &ven) || !(ven & 1U)) return -1;
    if (spmi_rd8_safe(sl, vd0, &cv)) return -2;
    if (yukino_pwrap_read16(sm, &smv) || !(smv & 1U)) return -3;
    if (yukino_pwrap_read16(st, &stv) || (stv & 1U)) return -4;
    if (yukino_pwrap_read16(sv, &srb)) return -5;
    uint32_t cvu = (uint32_t)cv * 6250U, csu = 500000U + (((uint32_t)srb >> 8) & 0x7FU) * 6250U;
    uint32_t tvu = (uint32_t)tv * 6250U, tsu = 500000U + (uint32_t)ts * 6250U;
    if (tsu < 750000U) tsu = 750000U;
    if (cvu < 550000U || cvu > 1150000U || csu < 700000U || csu > 1200000U) return -6;
    if (dir_only > 0) { if (tvu < cvu) tvu = cvu; if (tsu < csu) tsu = csu; }
    else if (dir_only < 0) { if (tvu > cvu) tvu = cvu; if (tsu > csu) tsu = csu; }
    for (int i = 0; i < 10 && (cvu != tvu || csu != tsu); ++i) {
        if (tvu > cvu || tsu > csu) {
            if (csu < tsu) {
                uint32_t nx = (tsu > cvu + 200000U) ? (cvu + 200000U) : tsu;
                if (nx > csu) {
                    uint8_t sel = (uint8_t)((nx - 500000U) / 6250U); uint16_t raw = 0;
                    if (yukino_pwrap_read16(se, &raw) || yukino_pwrap_write16(se, (uint16_t)((raw & ~0x7FU) | (sel & 0x7FU)))) return -7;
                    int ok = 0;
                    for (int p = 0; p < 25; ++p) { udelay_cnt(80U); if (!yukino_pwrap_read16(sv, &srb)) { uint32_t uv = 500000U + (((uint32_t)srb >> 8) & 0x7FU) * 6250U; if (uv >= 500000U + (uint32_t)sel * 6250U) { csu = uv; ok = 1; break; } } }
                    if (!ok) return -8;
                }
            }
            if (cvu < tvu) {
                uint32_t nx = (csu > 100000U && tvu > csu - 100000U) ? (csu - 100000U) : tvu;
                if (nx > cvu) {
                    uint8_t sel = (uint8_t)(nx / 6250U);
                    if (spmi_wr8_safe(sl, ve, sel)) return -9;
                    int ok = 0;
                    for (int p = 0; p < 25; ++p) { udelay_cnt(80U); if (!spmi_rd8_safe(sl, vd0, &cv) && cv >= sel) { cvu = (uint32_t)cv * 6250U; ok = 1; break; } }
                    if (!ok) return -10;
                }
            }
        } else {
            if (cvu > tvu) {
                uint32_t nx = (csu > 200000U && tvu < csu - 200000U) ? (csu - 200000U) : tvu;
                if (nx < cvu) {
                    uint8_t sel = (uint8_t)(nx / 6250U);
                    if (spmi_wr8_safe(sl, ve, sel)) return -11;
                    int ok = 0;
                    for (int p = 0; p < 25; ++p) { udelay_cnt(80U); if (!spmi_rd8_safe(sl, vd0, &cv) && cv <= sel) { cvu = (uint32_t)cv * 6250U; ok = 1; break; } }
                    if (!ok) return -12;
                }
            }
            if (csu > tsu) {
                uint32_t nx = (tsu < cvu + 100000U) ? (cvu + 100000U) : tsu;
                if (nx < 750000U) nx = 750000U;
                if (nx < csu) {
                    uint8_t sel = (uint8_t)((nx - 500000U) / 6250U); uint16_t raw = 0;
                    if (yukino_pwrap_read16(se, &raw) || yukino_pwrap_write16(se, (uint16_t)((raw & ~0x7FU) | (sel & 0x7FU)))) return -13;
                    int ok = 0;
                    for (int p = 0; p < 25; ++p) { udelay_cnt(80U); if (!yukino_pwrap_read16(sv, &srb)) { uint32_t uv = 500000U + (((uint32_t)srb >> 8) & 0x7FU) * 6250U; if (uv <= 500000U + (uint32_t)sel * 6250U) { csu = uv; ok = 1; break; } } }
                    if (!ok) return -14;
                }
            }
        }
    }
    return 0;
}
static void cpu_dvfs_apply_locked(int target, int temp_decic) {
    if (target == g_cpu_tier_cur) return;
    if (!g_cpu_init_logged) {
        g_cpu_init_logged = 1; uint8_t v1 = 0, v2 = 0;
        (void)spmi_rd8_safe(MT6315_VPROC1_SLAVE, MT6315_VPROC1_DBG0, &v1);
        (void)spmi_rd8_safe(MT6315_VPROC2_SLAVE, MT6315_VPROC2_DBG0, &v2);
        printf("YN:cpu init bl=%u ll=%u cci=%u v1=%umV v2=%umV\n",
               pll_con1_to_mhz(rd32(g_apmixed_va + APMIXED_ARMPLL_BL0_CON1)),
               pll_con1_to_mhz(rd32(g_apmixed_va + APMIXED_ARMPLL_LL_CON1)),
               pll_con1_to_mhz(rd32(g_apmixed_va + APMIXED_CCIPLL_CON1)),
               ((unsigned)v1 * 625U) / 100U, ((unsigned)v2 * 625U) / 100U);
    }
    const struct cpu_opp_tier *t = &g_cpu_tiers[target];
    /* Phase 1: raise any rail needing higher voltage BEFORE touching PLLs */
    int rc1 = cpu_rail_ramp(MT6315_VPROC1_SLAVE, MT6315_VPROC1_ELR, MT6315_VPROC1_DBG0, MT6315_VPROC1_DBG4,
                            MT6359_VSRAM_PROC1_ELR, MT6359_VSRAM_PROC1_MON, MT6359_VSRAM_PROC1_VOSEL, MT6359_VSRAM_PROC1_TRK0, t->v1, t->s1, +1);
    int rc2 = cpu_rail_ramp(MT6315_VPROC2_SLAVE, MT6315_VPROC2_ELR, MT6315_VPROC2_DBG0, MT6315_VPROC2_DBG4,
                            MT6359_VSRAM_PROC2_ELR, MT6359_VSRAM_PROC2_MON, MT6359_VSRAM_PROC2_VOSEL, MT6359_VSRAM_PROC2_TRK0, t->v2, t->s2, +1);
    if (rc1 == 0 && rc2 == 0) {
        /* Phase 2: switch all PLLs safely */
        cpu_set_all_plls(t);
        /* Phase 3: lower any rail needing lower voltage AFTER PLLs are lowered */
        rc1 = cpu_rail_ramp(MT6315_VPROC1_SLAVE, MT6315_VPROC1_ELR, MT6315_VPROC1_DBG0, MT6315_VPROC1_DBG4,
                            MT6359_VSRAM_PROC1_ELR, MT6359_VSRAM_PROC1_MON, MT6359_VSRAM_PROC1_VOSEL, MT6359_VSRAM_PROC1_TRK0, t->v1, t->s1, -1);
        rc2 = cpu_rail_ramp(MT6315_VPROC2_SLAVE, MT6315_VPROC2_ELR, MT6315_VPROC2_DBG0, MT6315_VPROC2_DBG4,
                            MT6359_VSRAM_PROC2_ELR, MT6359_VSRAM_PROC2_MON, MT6359_VSRAM_PROC2_VOSEL, MT6359_VSRAM_PROC2_TRK0, t->v2, t->s2, -1);
        g_cpu_tier_cur = target;
    }
    printf("YN:cpu tier=%d bl=%u ll=%u T=%d rc=%d/%d\n", target, t->bl_mhz, t->ll_mhz, temp_decic, rc1, rc2);
}
void yukino_cpu_dvfs_tick(int display_off, int temp_decic) {
    if (chopin_is_qemu || !g_apmixed_va || !g_spmi_va) return;
    if (display_off >= 0) __atomic_store_n(&g_cpu_last_disp_off, display_off ? 1 : 0, __ATOMIC_RELEASE);
    if (temp_decic > 0)   __atomic_store_n(&g_cpu_last_temp, temp_decic, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&g_cpu_dvfs_lock, 1, __ATOMIC_ACQUIRE)) return;
    int off = __atomic_load_n(&g_cpu_last_disp_off, __ATOMIC_ACQUIRE);
    int temp = __atomic_load_n(&g_cpu_last_temp, __ATOMIC_ACQUIRE);
    uint64_t now = cnt_now(), bu = __atomic_load_n(&g_cpu_boost_until, __ATOMIC_ACQUIRE);
    if (temp >= 455) g_cpu_thermal_active = 1;
    else if (temp <= 435) g_cpu_thermal_active = 0;
    int target = off ? 0 : g_cpu_thermal_active ? 1 : (now < bu && temp < 445) ? 3 : 2;
    cpu_dvfs_apply_locked(target, temp);
    __atomic_store_n(&g_cpu_dvfs_lock, 0, __ATOMIC_RELEASE);
}
void yukino_cpu_boost_hint(void) {
    if (chopin_is_qemu || !g_apmixed_va || !g_spmi_va) return;
    __atomic_store_n(&g_cpu_boost_until, cnt_now() + us_to_ticks(4000000U), __ATOMIC_RELEASE);
    if (g_cpu_tier_cur != 3 && !__atomic_load_n(&g_cpu_last_disp_off, __ATOMIC_ACQUIRE) && !g_cpu_thermal_active)
        yukino_cpu_dvfs_tick(-1, -1);
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
