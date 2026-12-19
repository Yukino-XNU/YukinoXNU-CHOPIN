/* SPDX-License-Identifier: MIT */
/* MT6893 SCP Core 0 + NanoHub SensorHub IPI driver for Xiaomi Chopin. */
#include <stdint.h>
#include <string.h>
#include <pexpert/device_tree.h>
#include <libkern/libkern.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

extern unsigned long ml_io_map(unsigned long phys_addr, unsigned long size);
extern int printf(const char *fmt, ...);

#define TOPCKGEN_PHYS          0x10000000UL
#define TOP_CLK_CFG_UPDATE     0x0004U
#define TOP_CLK_CFG_0          0x0010U
#define TOP_CLK_CFG_0_CLR      0x0018U
#define TOP_MUX_SCP_UPD_BIT    (1U << 2)
#define TOP_MUX_SCP_GATE_BIT   (1U << 23)
#define TOP_MUX_SCP_SEL_MASK   (7U << 16)

#define MTK_SIP_SCP_DVFS_CTRL  0xC2000232ULL
#define SCP_REQ_26M            1ULL
#define SCP_REQ_IFR            2ULL

#define SCP_SRAM_PHYS          0x10500000UL
#define SCP_CLK_PHYS           0x10721000UL
#define INFRA_PHYS             0x10001000UL
#define INFRA_IRQ_SET_OFS      0x0b14U
#define INFRA_IRQ_CLR_OFS      0x0b18U
#define SCP_CFG_PHYS           0x10724000UL
#define SCP_CORE0_PHYS         0x10730000UL
#define SCP_BTRK_PHYS          0x10752000UL
#define SCP_MBOX0_PHYS         0x107fb000UL
#define SCP_MBOX1_PHYS         0x107fc000UL
#define SCP_MBOX2_PHYS         0x107fd000UL
#define SCP_MBOX3_PHYS         0x107fe000UL
#define SCP_MBOX4_PHYS         0x107ff000UL

#define R_CLK_ENABLE_OFS       0x0004U
#define R_CPU0_SRAM_PD_OFS     0x0080U
#define R_SCP_TO_SPM_OFS       0x0094U
#define R_GIPC_IN_CLR_OFS      0x009cU
#define R_CORE0_SW_RSTN_CLR    0x0000U
#define R_CORE0_SW_RSTN_SET    0x0004U
#define R_CORE0_WDT_IRQ        0x0030U
#define R_CORE0_DRAM_ADDR      0x0044U
#define R_CORE0_DRAM_SIZE      0x0048U
#define R_CORE0_STATUS         0x0070U
#define R_CORE0_MON_PC         0x0080U
#define R_CORE0_MON_LR         0x0084U
#define R_CORE0_MON_SP         0x0088U
#define R_CORE0_MON_PC_LATCH   0x00d0U
#define R_CORE0_MON_LR_LATCH   0x00d4U

#define MBOX_SET_IRQ_OFS       0x0100U
#define MBOX_CLR_IRQ_OFS       0x010cU

#define MBOX1_PIN_READY0_BIT   (1U << 16)
#define MBOX1_PIN_READY0_OFS   (32U * 4U)
#define MBOX2_PIN_OUT_BIT      (1U << 0)
#define MBOX2_PIN_OUT_OFS      0U
#define MBOX2_PIN_IN_BIT       (1U << 17)
#define MBOX2_PIN_IN_OFS       (34U * 4U)

#define IPI_CHRE               1U
#define IPI_CHREX              2U
#define IPI_SENSOR             3U
#define SENSOR_HUB_SET_CONFIG  4U
#define SENSOR_HUB_SET_CUST    5U
#define SENSOR_HUB_RAW_DATA    10U
#define SENSOR_HUB_NOTIFY      6U
#define SCP_INIT_DONE          0U
#define SCP_FIFO_FULL          1U
#define SCP_DIRECT_PUSH        4U
#define DATA_ACTION            0U
#define RAW_ACTION             6U
#define ID_ACCELEROMETER       0U
#define ID_LIGHT               4U
#define ID_PICK_UP_GESTURE     24U
#define SENSOR_TYPE_ACCEL      1U
#define SENSOR_TYPE_LIGHT      5U
#define SENSOR_TYPE_PICKUP     25U
#define EVT_NO_SENSOR_CFG      0x00000300U
#define CONFIG_CMD_ENABLE      1U
#define SENSOR_RATE_ONCHANGE   0xFFFFFF01U
#define COMMS_SYNC             0x31U
#define CMD_COMMS_WRITE        0x00001091U
#define SCP_SENS_FIFO_OFFSET   0x00050000U
#define SCP_SENS_FIFO_SIZE     0x00100000U

struct __attribute__((packed)) chopin_config_cmd {
    uint32_t evtType; uint64_t latency; uint32_t rate;
    uint8_t sensorType, cmd; uint16_t flags;
};
_Static_assert(sizeof(struct chopin_config_cmd) == 20, "ConfigCmd size");

struct __attribute__((packed)) chopin_data_unit {
    uint8_t sensor_type, flush_action, reserve[2];
    uint64_t time_stamp;
    int32_t words[8];
};
_Static_assert(sizeof(struct chopin_data_unit) == 44, "data_unit_t size");

struct chopin_sensor_sample {
    int32_t lux, ax, ay, az;
    uint8_t has_als, has_accel, has_pickup, scp_ready;
};

static struct {
    unsigned long topck_va, infra_va, sram_va, clk_va, cfg_va, core0_va, btrk_va, mbox0_va, mbox1_va, mbox2_va, mbox3_va, mbox4_va, fifo_va;
    uint32_t dram_phys, dram_size, fifo_phys, fifo_bytes;
    uint32_t clk0_pre, clk0_post, sram0, sram1, sram3, seen_irq1, seen_irq2;
    uint32_t pre_st, pre_rst, pre_pc, pre_lr, pre_wdt;
    int64_t smc_ret;
    int wake_ret;
    uint32_t seq, ticks, ready_tick, als_cnt, acc_cnt, pick_cnt, chre_acks, push_cnt, last_wp, chre_tx_tick;
    int32_t last_lux, last_ax, last_ay, last_az;
    uint8_t inited, ready, chre_ready, cfg_stage, cfg_acked, did_reset, chre_wait;
} g_scp;

static int64_t scp_smc_call(uint64_t fn, uint64_t a1)
{
    register uint64_t r0 __asm__("x0") = fn;
    register uint64_t r1 __asm__("x1") = a1;
    register uint64_t r2 __asm__("x2") = 0;
    register uint64_t r3 __asm__("x3") = 0;
    __asm__ volatile("smc #0"
                     : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3)
                     :
                     : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
                       "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    return (int64_t)r0;
}

static inline uint32_t mmio_r32(unsigned long base, uint32_t ofs)
{
    uint32_t v = *(volatile const uint32_t *)(base + ofs);
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static inline void mmio_w32(unsigned long base, uint32_t ofs, uint32_t v)
{
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)(base + ofs) = v;
}

static uint64_t le64_at(const unsigned char *p)
{
    uint64_t v = 0;
    for (unsigned i = 0; i < 8U; ++i) v |= ((uint64_t)p[i]) << (i * 8U);
    return v;
}

static const uint32_t g_nh_crc_tbl[16] = {
    0x00000000U, 0x04C11DB7U, 0x09823B6EU, 0x0D4326D9U,
    0x130476DCU, 0x17C56B6BU, 0x1A864DB2U, 0x1E475005U,
    0x2608EDB8U, 0x22C9F00FU, 0x2F8AD6D6U, 0x2B4BCB61U,
    0x350C9B64U, 0x31CD86D3U, 0x3C8EA00AU, 0x384FBDBDU
};

static uint32_t nh_crc32_word(uint32_t crc, uint32_t data)
{
    crc ^= data;
    for (int i = 0; i < 8; ++i) crc = (crc << 4) ^ g_nh_crc_tbl[crc >> 28];
    return crc;
}

static uint32_t nh_crc32(const uint8_t *buf, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFU, i = 0;
    for (; i + 4U <= len; i += 4U) {
        uint32_t w = (uint32_t)buf[i] | ((uint32_t)buf[i+1U] << 8) |
                     ((uint32_t)buf[i+2U] << 16) | ((uint32_t)buf[i+3U] << 24);
        crc = nh_crc32_word(crc, w);
    }
    if (i < len) {
        uint32_t w = 0;
        for (uint32_t j = 0; i + j < len; ++j) w |= (uint32_t)buf[i+j] << (j * 8U);
        crc = nh_crc32_word(crc, w);
    }
    return crc;
}

static int scp_awake_op(uint32_t bit)
{
    if (!g_scp.infra_va) return -1;
    uint32_t mask = 1U << bit;
    mmio_w32(g_scp.infra_va, INFRA_IRQ_SET_OFS, 0xA0U | mask);
    int ret = -1;
    for (uint32_t n = 0; n < 20000U; ++n) {
        uint32_t tmp = mmio_r32(g_scp.infra_va, INFRA_IRQ_SET_OFS);
        if ((tmp & 0xE0U) != 0xA0U) break;
        if (((tmp & 0x0FU) & mask) == 0U) { ret = 0; break; }
        __asm__ volatile("yield" ::: "memory");
    }
    mmio_w32(g_scp.infra_va, INFRA_IRQ_CLR_OFS, 0xA0U | mask);
    return ret;
}

static int scp_mbox2_send(uint32_t ipi_id, const void *payload, uint32_t len)
{
    if (!g_scp.mbox2_va || len > 128U) return -1;
    if (mmio_r32(g_scp.mbox2_va, MBOX_SET_IRQ_OFS) & MBOX2_PIN_OUT_BIT) return -2;

    uint32_t pkt[34];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = ipi_id;
    pkt[1] = len;
    if (len) memcpy(&pkt[2], payload, len);

    int locked = (scp_awake_op(0U) == 0);
    for (uint32_t i = 0; i < 34U; ++i)
        mmio_w32(g_scp.mbox2_va, MBOX2_PIN_OUT_OFS + i * 4U, pkt[i]);
    __asm__ volatile("dsb sy" ::: "memory");
    mmio_w32(g_scp.mbox2_va, MBOX_SET_IRQ_OFS, MBOX2_PIN_OUT_BIT);
    if (locked) (void)scp_awake_op(1U);
    return 0;
}

static int scp_send_set_config(void)
{
    uint32_t req[12];
    memset(req, 0, sizeof(req));
    ((uint8_t *)req)[1] = SENSOR_HUB_SET_CONFIG;
    req[1] = g_scp.fifo_phys;
    req[2] = g_scp.fifo_bytes;
    return scp_mbox2_send(IPI_SENSOR, req, sizeof(req));
}

static int32_t bu27030_raw_to_lux(int32_t d0, int32_t d1, int32_t g0, int32_t g1, int32_t atime)
{
    if (d0 <= 0 || g0 <= 0 || g1 <= 0 || atime <= 0) return 0;
    if (d1 < 0) d1 = 0;
    int64_t d0_1k = ((int64_t)d0 * 100000LL) / ((int64_t)g0 * (int64_t)atime);
    int64_t d1_1k = ((int64_t)d1 * 100000LL) / ((int64_t)g1 * (int64_t)atime);
    int64_t vis_1k = d0_1k - (d1_1k * 3LL) / 4LL;
    if (vis_1k < d0_1k / 4LL) vis_1k = d0_1k / 4LL;
    int64_t lux = (vis_1k * 150LL) / 1000LL;
    if (lux < 0) lux = 0;
    if (lux > 100000) lux = 100000;
    return (int32_t)lux;
}

static int scp_send_raw_enable(uint8_t sid, uint32_t en)
{
    uint32_t req[12];
    memset(req, 0, sizeof(req));
    ((uint8_t *)req)[0] = sid;
    ((uint8_t *)req)[1] = SENSOR_HUB_RAW_DATA;
    req[1] = en;
    return scp_mbox2_send(IPI_SENSOR, req, sizeof(req));
}

static int scp_nanohub_enable(uint8_t sensor_type, uint32_t rate)
{
    struct chopin_config_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.evtType = EVT_NO_SENSOR_CFG;
    cmd.rate = rate;
    cmd.sensorType = sensor_type;
    cmd.cmd = CONFIG_CMD_ENABLE;

    uint8_t frame[10 + sizeof(cmd) + 4];
    uint32_t seq = ++g_scp.seq, reason = CMD_COMMS_WRITE;
    frame[0] = COMMS_SYNC;
    memcpy(&frame[1], &seq, 4);
    memcpy(&frame[5], &reason, 4);
    frame[9] = (uint8_t)sizeof(cmd);
    memcpy(&frame[10], &cmd, sizeof(cmd));
    uint32_t crc = nh_crc32(frame, 10U + (uint32_t)sizeof(cmd));
    memcpy(&frame[10 + sizeof(cmd)], &crc, 4);
    return scp_mbox2_send(IPI_CHRE, frame, sizeof(frame));
}

int chopin_scp_init(void)
{
    if (g_scp.inited) return 0;

    DTEntry node;
    const void *dtv = NULL;
    unsigned dtl = 0;
    uint64_t dram_pa = 0, dram_sz = 0;
    if (SecureDTLookupEntry(NULL, "/yukino-scp", &node) == kSuccess &&
        SecureDTGetProperty(node, "reg", &dtv, &dtl) == kSuccess && dtl == 16U) {
        const unsigned char *q = (const unsigned char *)dtv;
        dram_pa = le64_at(q);
        dram_sz = le64_at(q + 8U);
    }
    if (!dram_pa || dram_sz < (SCP_SENS_FIFO_OFFSET + SCP_SENS_FIFO_SIZE) ||
        dram_pa > 0xF0000000ULL) {
        printf("YukinoXNU: SCP no valid /yukino-scp reg (pa=0x%llx sz=0x%llx)\n",
               (unsigned long long)dram_pa, (unsigned long long)dram_sz);
        return -1;
    }

    g_scp.topck_va = ml_io_map(TOPCKGEN_PHYS,  0x1000UL);
    g_scp.infra_va = ml_io_map(INFRA_PHYS,     0x1000UL);
    g_scp.sram_va  = ml_io_map(SCP_SRAM_PHYS,  0x100000UL);
    g_scp.clk_va   = ml_io_map(SCP_CLK_PHYS,   0x1000UL);
    g_scp.cfg_va   = ml_io_map(SCP_CFG_PHYS,   0x1000UL);
    g_scp.core0_va = ml_io_map(SCP_CORE0_PHYS, 0x1000UL);
    g_scp.btrk_va  = ml_io_map(SCP_BTRK_PHYS,  0x1000UL);
    g_scp.mbox0_va = ml_io_map(SCP_MBOX0_PHYS, 0x1000UL);
    g_scp.mbox1_va = ml_io_map(SCP_MBOX1_PHYS, 0x1000UL);
    g_scp.mbox2_va = ml_io_map(SCP_MBOX2_PHYS, 0x1000UL);
    g_scp.mbox3_va = ml_io_map(SCP_MBOX3_PHYS, 0x1000UL);
    g_scp.mbox4_va = ml_io_map(SCP_MBOX4_PHYS, 0x1000UL);
    g_scp.dram_phys = (uint32_t)dram_pa;
    g_scp.dram_size = (uint32_t)dram_sz;
    g_scp.fifo_phys = g_scp.dram_phys + SCP_SENS_FIFO_OFFSET;
    g_scp.fifo_va   = ml_io_map((unsigned long)g_scp.fifo_phys, SCP_SENS_FIFO_SIZE);

    if (!g_scp.topck_va || !g_scp.infra_va || !g_scp.sram_va || !g_scp.clk_va || !g_scp.cfg_va ||
        !g_scp.core0_va || !g_scp.btrk_va || !g_scp.mbox0_va || !g_scp.mbox1_va || !g_scp.mbox2_va || !g_scp.mbox3_va || !g_scp.mbox4_va || !g_scp.fifo_va) {
        printf("YukinoXNU: SCP ml_io_map failed\n");
        return -1;
    }

    g_scp.clk0_pre = mmio_r32(g_scp.topck_va, TOP_CLK_CFG_0);
    mmio_w32(g_scp.topck_va, TOP_CLK_CFG_0_CLR, TOP_MUX_SCP_GATE_BIT | TOP_MUX_SCP_SEL_MASK);
    __asm__ volatile("dsb sy" ::: "memory");
    mmio_w32(g_scp.topck_va, TOP_CLK_CFG_UPDATE, TOP_MUX_SCP_UPD_BIT);
    __asm__ volatile("dsb sy" ::: "memory");
    g_scp.smc_ret = scp_smc_call(MTK_SIP_SCP_DVFS_CTRL, SCP_REQ_26M | SCP_REQ_IFR);
    if (g_scp.smc_ret != 0) g_scp.smc_ret = scp_smc_call(MTK_SIP_SCP_DVFS_CTRL, SCP_REQ_26M);
    g_scp.clk0_post = mmio_r32(g_scp.topck_va, TOP_CLK_CFG_0);

    uint32_t sram0 = mmio_r32(g_scp.sram_va, 0);
    uint32_t sram1 = mmio_r32(g_scp.sram_va, 4);
    uint32_t sram3 = mmio_r32(g_scp.sram_va, 12);
    g_scp.sram0 = sram0; g_scp.sram1 = sram1; g_scp.sram3 = sram3;
    uint32_t st0 = mmio_r32(g_scp.core0_va, R_CORE0_STATUS);
    uint32_t pc0 = mmio_r32(g_scp.core0_va, R_CORE0_MON_PC);
    g_scp.pre_st = st0; g_scp.pre_rst = mmio_r32(g_scp.core0_va, R_CORE0_SW_RSTN_CLR);
    g_scp.pre_pc = pc0; g_scp.pre_lr = mmio_r32(g_scp.core0_va, R_CORE0_MON_LR);
    g_scp.pre_wdt = mmio_r32(g_scp.core0_va, R_CORE0_WDT_IRQ);

    uint32_t unit_sz = (uint32_t)sizeof(struct chopin_data_unit);
    g_scp.fifo_bytes = ((SCP_SENS_FIFO_SIZE - 16U) / unit_sz) * unit_sz;
    mmio_w32(g_scp.fifo_va, 0,  0);
    mmio_w32(g_scp.fifo_va, 4,  0);
    mmio_w32(g_scp.fifo_va, 8,  g_scp.fifo_bytes);
    mmio_w32(g_scp.fifo_va, 12, 0);

    mmio_w32(g_scp.core0_va, R_CORE0_DRAM_ADDR, g_scp.dram_phys);
    mmio_w32(g_scp.core0_va, R_CORE0_DRAM_SIZE, g_scp.dram_size);
    __asm__ volatile("dsb sy" ::: "memory");
    mmio_w32(g_scp.core0_va, R_CORE0_SW_RSTN_CLR, 1U);
    __asm__ volatile("dsb sy" ::: "memory");

    g_scp.wake_ret = -99;
    g_scp.inited = 1;
    printf("YukinoXNU: SCP core0 released dram=0x%x/0x%x fifo=0x%x sram=%08x/%08x st=%x pc=%x\n",
           g_scp.dram_phys, g_scp.dram_size, g_scp.fifo_phys, sram0, sram1, st0, pc0);
    return 0;
}

static void scp_drain_fifo(struct chopin_sensor_sample *out, uint32_t override_wp)
{
    uint32_t rp = mmio_r32(g_scp.fifo_va, 0);
    uint32_t hw_wp = mmio_r32(g_scp.fifo_va, 4);
    uint32_t fsz = mmio_r32(g_scp.fifo_va, 8);
    uint32_t unit_sz = (uint32_t)sizeof(struct chopin_data_unit);
    uint32_t wp = hw_wp;
    if (override_wp != 0xFFFFFFFFU && override_wp < fsz && (override_wp % unit_sz) == 0U)
        wp = override_wp;
    if (!fsz || fsz > SCP_SENS_FIFO_SIZE - 16U || rp >= fsz || wp >= fsz) return;
    if ((rp % unit_sz) != 0U || (wp % unit_sz) != 0U) return;

    uint32_t budget = 256U;
    while (rp != wp && budget--) {
        uint32_t raw[11];
        for (uint32_t i = 0; i < 11U; ++i)
            raw[i] = mmio_r32(g_scp.fifo_va, 16U + rp + i * 4U);
        struct chopin_data_unit u;
        memcpy(&u, raw, sizeof(u));
        rp += unit_sz;
        if (rp >= fsz) rp = 0;

        if (u.sensor_type == ID_LIGHT && u.flush_action == RAW_ACTION) {
            int32_t lux = u.words[0] > 0 ? u.words[0] :
                bu27030_raw_to_lux(u.words[1], u.words[2], u.words[3], u.words[4], u.words[5]);
            int32_t prev = g_scp.last_lux;
            int32_t diff = lux - prev;
            if (diff < 0) diff = -diff;
            g_scp.als_cnt++; g_scp.last_lux = lux;
            out->has_als = 1; out->lux = lux;
            if (g_scp.als_cnt == 1U || (diff >= 15 && diff * 5 >= prev))
                printf("YukinoXNU: SCP ALS lux=%d (d0=%d d1=%d g=%d/%d t=%d)\n",
                       lux, u.words[1], u.words[2], u.words[3], u.words[4], u.words[5]);
        } else if (u.flush_action == DATA_ACTION) {
            if (u.sensor_type == ID_LIGHT && u.words[0] > 0 && u.words[0] <= 200000) {
                g_scp.als_cnt++; g_scp.last_lux = u.words[0];
                out->has_als = 1; out->lux = u.words[0];
                if (g_scp.als_cnt == 1U)
                    printf("YukinoXNU: SCP first ALS lux=%d\n", u.words[0]);
            } else if (u.sensor_type == ID_ACCELEROMETER &&
                       u.words[0] > -80000 && u.words[0] < 80000 &&
                       u.words[1] > -80000 && u.words[1] < 80000 &&
                       u.words[2] > -80000 && u.words[2] < 80000) {
                g_scp.acc_cnt++;
                g_scp.last_ax = u.words[0]; g_scp.last_ay = u.words[1]; g_scp.last_az = u.words[2];
                out->has_accel = 1; out->ax = u.words[0]; out->ay = u.words[1]; out->az = u.words[2];
                if (g_scp.acc_cnt == 1U)
                    printf("YukinoXNU: SCP first ACCEL ax=%d ay=%d az=%d\n",
                           u.words[0], u.words[1], u.words[2]);
            } else if (u.sensor_type == ID_PICK_UP_GESTURE && u.words[0] == 1) {
                g_scp.pick_cnt++; out->has_pickup = 1;
                printf("YukinoXNU: SCP PICK_UP_GESTURE prob=%d\n", u.words[0]);
            }
        }
    }
    mmio_w32(g_scp.fifo_va, 0, rp);
}

void chopin_scp_poll(struct chopin_sensor_sample *out)
{
    memset(out, 0, sizeof(*out));
    if (!g_scp.inited) return;
    g_scp.ticks++;

    uint32_t irq1 = mmio_r32(g_scp.mbox1_va, MBOX_CLR_IRQ_OFS);
    if (irq1) {
        g_scp.seen_irq1 |= irq1;
        uint32_t msg = mmio_r32(g_scp.mbox1_va, MBOX1_PIN_READY0_OFS);
        if ((irq1 & MBOX1_PIN_READY0_BIT) || msg == 0x00180000U) {
            if (!g_scp.ready) {
                g_scp.ready = 1; g_scp.ready_tick = g_scp.ticks;
                printf("YukinoXNU: SCP core0 READY! irq1=0x%x msg=0x%x tick=%u\n", irq1, msg, g_scp.ticks);
            }
        }
        mmio_w32(g_scp.mbox1_va, MBOX_CLR_IRQ_OFS, irq1);
        mmio_w32(g_scp.cfg_va, R_GIPC_IN_CLR_OFS, 0x000FFFFFU);
        mmio_w32(g_scp.cfg_va, R_SCP_TO_SPM_OFS, 1U);
    }
    if (!g_scp.ready && (g_scp.ticks == 100U || g_scp.ticks == 300U || (g_scp.ticks % 500U) == 0U)) {
        g_scp.wake_ret = scp_awake_op(0U);
        if (g_scp.wake_ret == 0) {
            (void)scp_awake_op(1U);
            g_scp.ready = 1; g_scp.ready_tick = g_scp.ticks;
            printf("YukinoXNU: SCP core0 ALIVE via awake_lock! tick=%u\n", g_scp.ticks);
        }
    }

    uint32_t irq2 = mmio_r32(g_scp.mbox2_va, MBOX_CLR_IRQ_OFS);
    if (irq2) {
        g_scp.seen_irq2 |= irq2;
        if (irq2 & MBOX2_PIN_IN_BIT) {
            uint32_t rx[30];
            for (uint32_t i = 0; i < 30U; ++i)
                rx[i] = mmio_r32(g_scp.mbox2_va, MBOX2_PIN_IN_OFS + i * 4U);
            mmio_w32(g_scp.mbox2_va, MBOX_CLR_IRQ_OFS, MBOX2_PIN_IN_BIT);
            mmio_w32(g_scp.cfg_va, R_GIPC_IN_CLR_OFS, 0x000FFFFFU);
            mmio_w32(g_scp.cfg_va, R_SCP_TO_SPM_OFS, 1U);

            uint32_t ipi_id = rx[0], ipi_len = rx[1];
            const uint8_t *q = (const uint8_t *)&rx[2];
            if (ipi_id == IPI_SENSOR && ipi_len >= 4U) {
                if (q[1] == SENSOR_HUB_NOTIFY && q[2] == SCP_INIT_DONE) {
                    if (!g_scp.chre_ready) {
                        g_scp.chre_ready = 1;
                        g_scp.ready = 1;
                        g_scp.ready_tick = g_scp.ticks;
                        printf("YukinoXNU: SCP NanoHub INIT_DONE! tick=%u\n", g_scp.ticks);
                    }
                } else if (q[1] == SENSOR_HUB_NOTIFY && (q[2] == SCP_DIRECT_PUSH || q[2] == SCP_FIFO_FULL)) {
                    uint32_t cwp = 0;
                    if (ipi_len >= 12U) memcpy(&cwp, &q[8], 4);
                    g_scp.push_cnt++;
                    g_scp.last_wp = cwp;
                    scp_drain_fifo(out, 0xFFFFFFFFU);
                } else if (q[1] == SENSOR_HUB_SET_CONFIG) {
                    g_scp.cfg_acked = 1;
                    printf("YukinoXNU: SCP SET_CONFIG ack err=%u\n", (unsigned)q[2]);
                } else {
                    int32_t d0 = 0, d1 = 0, d2 = 0, d3 = 0;
                    if (ipi_len >= 8U)  memcpy(&d0, &q[4], 4);
                    if (ipi_len >= 12U) memcpy(&d1, &q[8], 4);
                    if (ipi_len >= 16U) memcpy(&d2, &q[12], 4);
                    if (ipi_len >= 20U) memcpy(&d3, &q[16], 4);
                    printf("YukinoXNU: SCP RSP st=%u act=%u err=%d d=(%d,%d,%d,%d)\n",
                           (unsigned)q[0], (unsigned)q[1], (int)(int8_t)q[2], d0, d1, d2, d3);
                }
            } else if (ipi_id == IPI_CHRE) {
                g_scp.chre_acks++;
                g_scp.chre_wait = 0;
                uint32_t rseq = 0, rrsn = 0;
                if (ipi_len >= 10U) { memcpy(&rseq, &q[1], 4); memcpy(&rrsn, &q[5], 4); }
                printf("YukinoXNU: SCP CHRE rx len=%u sync=%x seq=%u rsn=%x dlen=%u d0=%x\n",
                       ipi_len, (unsigned)q[0], rseq, rrsn,
                       ipi_len >= 10U ? (unsigned)q[9] : 0U,
                       ipi_len >= 11U ? (unsigned)q[10] : 0U);
                uint32_t tok = ipi_len;
                (void)scp_mbox2_send(IPI_CHREX, &tok, 4U);
            }
        }
        if (irq2 & ~MBOX2_PIN_IN_BIT)
            mmio_w32(g_scp.mbox2_va, MBOX_CLR_IRQ_OFS, irq2 & ~MBOX2_PIN_IN_BIT);
    }

    if (g_scp.chre_ready && g_scp.cfg_stage < 5U) {
        int chre_ok = !g_scp.chre_wait || (g_scp.ticks - g_scp.chre_tx_tick >= 25U);
        if (chre_ok) {
            if (g_scp.cfg_stage == 0U && scp_send_set_config() == 0) {
                g_scp.cfg_stage = 1U;
            } else if (g_scp.cfg_stage == 1U && (g_scp.cfg_acked || (g_scp.ticks - g_scp.ready_tick >= 40U)) &&
                       scp_nanohub_enable(SENSOR_TYPE_LIGHT, 5U * 1024U) == 0) {
                g_scp.cfg_stage = 2U; g_scp.chre_wait = 1; g_scp.chre_tx_tick = g_scp.ticks;
            } else if (g_scp.cfg_stage == 2U && scp_nanohub_enable(SENSOR_TYPE_ACCEL, 25U * 1024U) == 0) {
                g_scp.cfg_stage = 3U; g_scp.chre_wait = 1; g_scp.chre_tx_tick = g_scp.ticks;
            } else if (g_scp.cfg_stage == 3U && scp_nanohub_enable(SENSOR_TYPE_PICKUP, SENSOR_RATE_ONCHANGE) == 0) {
                g_scp.cfg_stage = 4U; g_scp.chre_wait = 1; g_scp.chre_tx_tick = g_scp.ticks;
            } else if (g_scp.cfg_stage == 4U && scp_send_raw_enable(ID_LIGHT, 1U) == 0) {
                g_scp.cfg_stage = 5U; g_scp.chre_tx_tick = g_scp.ticks;
                printf("YukinoXNU: SCP sensors enabled (BU27030 ALS + ACCEL + PICKUP)\n");
            }
        }
    }

    if (g_scp.cfg_stage >= 1U)
        scp_drain_fifo(out, 0xFFFFFFFFU);
    out->scp_ready = g_scp.ready;

    if (g_scp.ticks == 100U || g_scp.ticks == 300U ||
        ((!g_scp.ready || (g_scp.als_cnt == 0U && g_scp.acc_cnt == 0U)) && (g_scp.ticks % 250U) == 0U) ||
        (g_scp.ticks % 500U) == 0U) {
        uint32_t pc = mmio_r32(g_scp.core0_va, R_CORE0_MON_PC);
        uint32_t rp = mmio_r32(g_scp.fifo_va, 0), wp = mmio_r32(g_scp.fifo_va, 4);
        printf("YukinoXNU: SCP stat rdy=%u chre=%u cfg=%u/%u ack=%u push=%u(%u) als=%u(%d) acc=%u(%d,%d,%d) pick=%u fifo=%u/%u pc=%x\n",
               g_scp.ready, g_scp.chre_ready, g_scp.cfg_stage, g_scp.cfg_acked,
               g_scp.chre_acks, g_scp.push_cnt, g_scp.last_wp, g_scp.als_cnt, g_scp.last_lux,
               g_scp.acc_cnt, g_scp.last_ax, g_scp.last_ay, g_scp.last_az,
               g_scp.pick_cnt, rp, wp, pc);
        if (!g_scp.ready && !g_scp.did_reset && g_scp.ticks >= 150U) {
            g_scp.did_reset = 1;
            mmio_w32(g_scp.core0_va, R_CORE0_SW_RSTN_SET, 1U);
            __asm__ volatile("dsb sy" ::: "memory");
            for (uint32_t d = 0; d < 50000U; ++d) __asm__ volatile("yield" ::: "memory");
            uint32_t rs = mmio_r32(g_scp.core0_va, R_CORE0_SW_RSTN_CLR);
            mmio_w32(g_scp.core0_va, R_CORE0_DRAM_ADDR, g_scp.dram_phys);
            mmio_w32(g_scp.core0_va, R_CORE0_DRAM_SIZE, g_scp.dram_size);
            __asm__ volatile("dsb sy" ::: "memory");
            mmio_w32(g_scp.core0_va, R_CORE0_SW_RSTN_CLR, 1U);
            __asm__ volatile("dsb sy" ::: "memory");
            printf("YukinoXNU: SCP hard reset rs=%x rc=%x\n", rs, mmio_r32(g_scp.core0_va, R_CORE0_SW_RSTN_CLR));
        }
        if (!g_scp.ready || g_scp.cfg_stage < 4U) {
            printf("YukinoXNU: SCP dbg pre=(%x,%x,%x,%x,%x) now=(st=%x rst=%x lr=%x sp=%x lpc=%x llr=%x wdt=%x)\n",
                   g_scp.pre_st, g_scp.pre_rst, g_scp.pre_pc, g_scp.pre_lr, g_scp.pre_wdt,
                   mmio_r32(g_scp.core0_va, R_CORE0_STATUS), mmio_r32(g_scp.core0_va, R_CORE0_SW_RSTN_CLR),
                   mmio_r32(g_scp.core0_va, R_CORE0_MON_LR), mmio_r32(g_scp.core0_va, R_CORE0_MON_SP),
                   mmio_r32(g_scp.core0_va, R_CORE0_MON_PC_LATCH), mmio_r32(g_scp.core0_va, R_CORE0_MON_LR_LATCH),
                   mmio_r32(g_scp.core0_va, R_CORE0_WDT_IRQ));
            printf("YukinoXNU: SCP reg smc=%lld btrk=%x mb=(%x,%x,%x,%x,%x) sram=(%x,%x,%x,%x,%x)\n",
                   (long long)g_scp.smc_ret, mmio_r32(g_scp.btrk_va, 0),
                   mmio_r32(g_scp.mbox0_va, MBOX_CLR_IRQ_OFS), mmio_r32(g_scp.mbox1_va, MBOX_CLR_IRQ_OFS),
                   mmio_r32(g_scp.mbox2_va, MBOX_CLR_IRQ_OFS), mmio_r32(g_scp.mbox3_va, MBOX_CLR_IRQ_OFS),
                   mmio_r32(g_scp.mbox4_va, MBOX_CLR_IRQ_OFS),
                   mmio_r32(g_scp.sram_va, 0x14), mmio_r32(g_scp.sram_va, 0x18),
                   mmio_r32(g_scp.sram_va, 0x28), mmio_r32(g_scp.sram_va, 0x30), mmio_r32(g_scp.sram_va, 0x34));
        }
    }
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
