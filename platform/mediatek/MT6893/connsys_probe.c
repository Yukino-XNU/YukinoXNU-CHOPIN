/* SPDX-License-Identifier: GPL-2.0-only
 * MT6893 (xiaomi-chopin) CONNSYS / MT6635 SoC3.0 native Wi-Fi runtime & IO80211 backend.
 */
#include <libkern/libkern.h>
#include <pexpert/device_tree.h>
#include <string.h>
#include <lk/xnu_wifi.h>
#include <lk/wifi_station.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <kern/clock.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

extern void IOLog(const char *fmt, ...);
extern unsigned long ml_io_map(unsigned long, unsigned long);
extern unsigned long ml_io_map_unmappable(unsigned long, unsigned long, unsigned int);
extern int yukino_pwrap_read16(unsigned int addr, unsigned short *out);
extern int yukino_pwrap_write16(unsigned int addr, unsigned short val);
extern int chopin_bluetooth_bridge_start(void);
extern void chopin_bluetooth_bridge_rx(const unsigned char *bytes, unsigned length);
extern void chopin_bluetooth_bridge_stats(unsigned *ready, unsigned *conn, unsigned *drops);
extern kern_return_t thread_terminate(thread_t);

static inline unsigned long long cnt_now(void)
{
    unsigned long long c;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(c));
    return c;
}

static unsigned long long us_to_ticks(unsigned us)
{
    unsigned long long f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return (f * (unsigned long long)us) / 1000000ULL;
}

static void udelay_cnt(unsigned us)
{
    unsigned long long s = cnt_now(), dt = us_to_ticks(us);
    while ((cnt_now() - s) < dt)
        __asm__ volatile("yield" ::: "memory");
}

__attribute__((noinline)) static unsigned rd32(unsigned long b)
{
    unsigned v = *(volatile unsigned *)b;
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}

__attribute__((noinline)) static void wr32(unsigned long b, unsigned v)
{
    __asm__ volatile("dmb oshst" ::: "memory");
    *(volatile unsigned *)b = v;
    __asm__ volatile("dsb osh" ::: "memory");
}

__attribute__((noinline)) static void rmw32(unsigned long b, unsigned clr, unsigned set)
{
    wr32(b, (rd32(b) & ~clr) | set);
}

struct conn_op {
    unsigned char bank, op; /* 0=rmw, 1=wr, 2=poll(mask==val), 3=delay_us */
    unsigned short off;
    unsigned mask, val;
};

__attribute__((noinline)) static int run_ops(const unsigned long *va, const struct conn_op *seq, unsigned count,
                   unsigned long wk_bank, unsigned *wk_out, int err_base)
{
    for (unsigned i = 0; i < count; ++i) {
        if (seq[i].op == 3U) {
            udelay_cnt(seq[i].val);
            continue;
        }
        unsigned long addr = va[seq[i].bank] + seq[i].off;
        if (seq[i].op == 0U) {
            wr32(addr, (rd32(addr) & seq[i].mask) | seq[i].val);
        } else if (seq[i].op == 1U) {
            wr32(addr, seq[i].val);
        } else {
            unsigned long long s = cnt_now(), dt = us_to_ticks(20000U);
            unsigned v;
            while (((v = rd32(addr)) & seq[i].mask) != seq[i].val) {
                if ((cnt_now() - s) >= dt) {
                    if (wk_out)
                        *wk_out = v;
                    return err_base - (int)i;
                }
                udelay_cnt(20U);
            }
            if (seq[i].bank == wk_bank && wk_out)
                *wk_out = v;
        }
    }
    return 0;
}

static unsigned long long le64_at(const unsigned char *p)
{
    unsigned long long v = 0;
    for (unsigned b = 0; b < 8U; ++b)
        v |= (unsigned long long)p[b] << (b * 8U);
    return v;
}

static inline unsigned le16_at(const volatile unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static inline unsigned le32_at(const volatile unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static void put16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

static void put32(unsigned char *p, unsigned v)
{
    put16(p, v);
    put16(p + 2U, v >> 16);
}

__attribute__((noinline)) static int poll_reg(unsigned long reg, unsigned mask, unsigned val,
                                              int want_eq, unsigned us, unsigned *last)
{
    unsigned long long s = cnt_now(), dt = us_to_ticks(us);
    for (;;) {
        unsigned v = rd32(reg);
        if (last)
            *last = v;
        if (((v & mask) == val) == (want_eq != 0))
            return 0;
        if ((cnt_now() - s) >= dt)
            return -1;
        udelay_cnt(20U);
    }
}

__attribute__((noinline)) static void io_zero(volatile unsigned char *dst, unsigned len)
{
    volatile unsigned *d32 = (volatile unsigned *)(void *)dst;
    for (unsigned i = 0, n = len >> 2; i < n; ++i)
        d32[i] = 0U;
}

__attribute__((noinline)) static void io_copy(volatile unsigned char *dst, const volatile unsigned char *src, unsigned len)
{
    if (!(((unsigned long)dst ^ (unsigned long)src) & 7UL)) {
        while (len && ((unsigned long)src & 7UL)) { *dst++ = *src++; --len; }
        volatile unsigned long long *d64 = (volatile unsigned long long *)(void *)dst;
        const volatile unsigned long long *s64 = (const volatile unsigned long long *)(const void *)src;
        unsigned n = len >> 3;
        for (unsigned i = 0; i < n; ++i) d64[i] = s64[i];
        dst += n << 3; src += n << 3; len &= 7U;
    } else if (!(((unsigned long)dst ^ (unsigned long)src) & 3UL)) {
        while (len && ((unsigned long)src & 3UL)) { *dst++ = *src++; --len; }
        volatile unsigned *d32 = (volatile unsigned *)(void *)dst;
        const volatile unsigned *s32 = (const volatile unsigned *)(const void *)src;
        unsigned n = len >> 2;
        for (unsigned i = 0; i < n; ++i) d32[i] = s32[i];
        dst += n << 2; src += n << 2; len &= 3U;
    }
    while (len--)
        *dst++ = *src++;
}

__attribute__((noinline)) static int find_bundle_item(const volatile unsigned char *fw, unsigned long long fw_sz,
                                                      unsigned want_type, const volatile unsigned char **out_p,
                                                      unsigned *out_sz)
{
    static const char magic[8] = {'Y', 'U', 'K', 'W', 'I', 'F', 'I', '1'};
    if (!fw || fw_sz < 128ULL)
        return -1;
    for (unsigned k = 0; k < 8U; ++k) {
        if ((char)fw[k] != magic[k])
            return -1;
    }
    unsigned cnt = le32_at(fw + 12U);
    if (cnt > 6U)
        cnt = 6U;
    for (unsigned i = 0; i < cnt; ++i) {
        const volatile unsigned char *e = fw + 32U + i * 16U;
        unsigned off = le32_at(e + 4U), sz = le32_at(e + 8U);
        if (le32_at(e) == want_type && off >= 128U && (unsigned long long)off + sz <= fw_sz) {
            *out_p = fw + off;
            *out_sz = sz;
            return 0;
        }
    }
    return -2;
}

static struct chopin_wifi_state {
    unsigned long va[14];
    unsigned long wf;
    volatile unsigned char *dma;
    unsigned dma_pa, txi, dtxi, rxi[2], rx_ex[3];
    unsigned char seq, scan_seq, ch_tok;
    unsigned stage, aid, wf_mcu, rf_dbg;
    int probe_err, net_rc;
    unsigned st, sec, total_sec, sy, eh0, eh1, ev;
    int err, rt_cap, rt_sc;
    unsigned rt_id, rt_r0, rt_r1, rt_bcn, rt_ev0, rt_ev1, rt_r0h, phy_idle, phy_idle5, phy_idle11, phy_cal, phy_md, wf0_glo, wf0_int, wf0_idx;
    unsigned char rt_mac[6];
    char rt_ssid[24];
    unsigned ready, enabled, scan_active, scan_ios, scan_received;
    unsigned scan_fallback, scan_measured, scan_2g, scan_5g;
    unsigned long long scan_ts;
    unsigned ch_granted, sta_ch, tx_seq, eapol_step, tx_data, rx_data, retry_cnt, tx_2g_spe, tx_2g_rate;
    unsigned long long sta_ts, retry_ts;
    unsigned auth_pending, auth_flushed, auth_recovered;
    struct lk_wifi_station_status sta;
    struct lk_wifi_join join;
    struct lk_wifi_bss ap;
    unsigned char snonce[32], ptk[64], gtk[32];
    unsigned char gtk_id, gtk_len;
    unsigned run_ms, run_hb_idx;
    unsigned last_rx_ms, last_tx_ms, last_bcn_ms, last_bcn_ch, bcn_cnt;
    unsigned run_ev_tot[4], run_ev_log[4];
    unsigned bss_absent_flag;
    unsigned long long tx_busy[4];
    unsigned short tx_ts_ms[256];
    unsigned tx_busy_stall, txfd_freed, tx_full_ms, wdog_ms;
    struct {
        unsigned char ht, vht, he, he_op_ok, wmm, ampdu;
        unsigned char ht_mcs0, ht_mcs1, ht_op1, vht_bw, vht_s1;
        unsigned short ht_cap, vht_rx_mcs, vht_tx_mcs, he_rx_mcs, he_tx_mcs;
        unsigned vht_cap;
        unsigned char he_mac[6], he_phy[11], he_op[6];
    } peer;
    char bt_stat[160];
    unsigned long btif_va;
    unsigned bt_live, bt_tx_cnt, bt_rx_cnt, bt_err;
    volatile int probed;
} g_fd;

static unsigned char g_rt_buf[1600];
static unsigned char g_tx_pkt[1664];
static unsigned char g_rx_eth_raw[1608] __attribute__((aligned(8)));
static unsigned char *g_rx_eth = g_rx_eth_raw;
static volatile unsigned g_wifi_run_ready;
int yukino_wifi_is_run(void) { return __atomic_load_n(&g_wifi_run_ready, __ATOMIC_ACQUIRE) != 0U; }

__attribute__((noinline)) static void dyn_copy(const unsigned long *va, unsigned dst,
                                               const volatile unsigned char *src, unsigned sz)
{
    wr32(va[5] + 0x1120U, dst);
    (void)rd32(va[5] + 0x1120U);
    io_copy((volatile unsigned char *)va[12], src, sz);
    __asm__ volatile("dsb sy" ::: "memory");
}

/* Keep 0x100000..0x1fffff untouched for pearl_usb.c yuk_gps EMI slice! */
#define SOC3_RX0_CNT      256U
#define SOC3_RX0_MASK     (SOC3_RX0_CNT - 1U)
#define SOC3_RX0_BUF_OFF  0x200000U
#define SOC3_RX1_CNT      256U
#define SOC3_RX1_DESC_OFF 0x025000U
#define SOC3_RX1_BUF_OFF  0x300000U
#define SOC3_RX2_CNT      128U
#define SOC3_RX2_DESC_OFF 0x026000U
#define SOC3_RX2_BUF_OFF  0x500000U
#define SOC3_RX3_CNT      16U
#define SOC3_RX3_DESC_OFF 0x026800U
#define SOC3_RX3_BUF_OFF  0x420000U
#define SOC3_TX0_CNT      256U
#define SOC3_TX0_MASK     (SOC3_TX0_CNT - 1U)
#define SOC3_TX0_BUF_OFF  0x440000U
#define SOC3_DMA_MAP_SZ   0x580000U

static const unsigned soc3_rxex_cnt[3]  = { SOC3_RX1_CNT, SOC3_RX2_CNT, SOC3_RX3_CNT };
static const unsigned soc3_rxex_desc[3] = { SOC3_RX1_DESC_OFF, SOC3_RX2_DESC_OFF, SOC3_RX3_DESC_OFF };
static const unsigned soc3_rxex_buf[3]  = { SOC3_RX1_BUF_OFF, SOC3_RX2_BUF_OFF, SOC3_RX3_BUF_OFF };

__attribute__((noinline, minsize)) static void soc3_init_wfdma0_rx_descs(struct chopin_wifi_state *fd)
{
    volatile unsigned *rxd0 = (volatile unsigned *)(void *)(fd->dma + 0x1000U);
    for (unsigned i = 0; i < SOC3_RX0_CNT; ++i) {
        rxd0[i * 4U] = fd->dma_pa + SOC3_RX0_BUF_OFF + i * 0x1000U;
        rxd0[i * 4U + 1U] = 4096U << 16;
        rxd0[i * 4U + 2U] = rxd0[i * 4U + 3U] = 0U;
    }
    for (unsigned q = 0; q < 3U; ++q) {
        unsigned cnt = soc3_rxex_cnt[q];
        volatile unsigned *rxd = (volatile unsigned *)(void *)(fd->dma + soc3_rxex_desc[q]);
        for (unsigned i = 0; i < cnt; ++i) {
            rxd[i * 4U] = fd->dma_pa + soc3_rxex_buf[q] + i * 0x1000U;
            rxd[i * 4U + 1U] = 4096U << 16;
            rxd[i * 4U + 2U] = rxd[i * 4U + 3U] = 0U;
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

__attribute__((noinline)) static void wfdma_recycle_rx(struct chopin_wifi_state *fd, unsigned hit, unsigned ri)
{
    unsigned rdoff = 0x1000U * (hit + 1U), rboff = hit ? 0x40000U : SOC3_RX0_BUF_OFF;
    unsigned mask = hit ? 63U : SOC3_RX0_MASK;
    volatile unsigned *rdm = (volatile unsigned *)(void *)(fd->dma + rdoff + ri * 16U);
    rdm[0] = fd->dma_pa + rboff + ri * 0x1000U;
    rdm[1] = 4096U << 16;
    rdm[2] = 0U;
    rdm[3] = 0U;
    __asm__ volatile("dsb sy" ::: "memory");
    wr32(fd->wf + 0x0508U + (hit << 12), ri);
    fd->rxi[hit] = (ri + 1U) & mask;
}

__attribute__((noinline)) static void wfdma_recycle_rx_ex(struct chopin_wifi_state *fd, unsigned q, unsigned cur)
{
    unsigned idx = q - 1U;
    unsigned dbase = soc3_rxex_desc[idx];
    unsigned bbase = soc3_rxex_buf[idx];
    unsigned mask = soc3_rxex_cnt[idx] - 1U;
    volatile unsigned *rdm = (volatile unsigned *)(void *)(fd->dma + dbase + cur * 16U);
    rdm[0] = fd->dma_pa + bbase + cur * 0x1000U;
    rdm[1] = 4096U << 16;
    rdm[2] = 0U;
    rdm[3] = 0U;
    __asm__ volatile("dsb sy" ::: "memory");
    wr32(fd->wf + 0x0508U + q * 0x10U, cur);
    fd->rx_ex[idx] = (cur + 1U) & mask;
}

__attribute__((noinline)) static unsigned tx16_kick(unsigned char cid, unsigned char setq, unsigned pft,
                                                    const unsigned char *pay, unsigned pay_len)
{
    struct chopin_wifi_state *fd = &g_fd;
    unsigned ti = fd->txi & 15U, tot = 64U + pay_len;
    volatile unsigned char *tbuf = fd->dma + 0x4000U + ti * 0x1000U;
    volatile unsigned *td = (volatile unsigned *)(void *)(fd->dma + ti * 16U);
    volatile unsigned *t32 = (volatile unsigned *)(void *)tbuf;
    io_zero(tbuf, 64U);
    if (pay_len) {
        if (pay) io_copy(tbuf + 64U, pay, pay_len);
        else io_zero(tbuf + 64U, (pay_len + 3U) & ~3U);
    }
    t32[0] = (tot & 0xffffU) | (pft << 23);
    t32[1] = 1U << 16;
    t32[8] = (tot - 32U) & 0xffffU;
    unsigned char s = fd->seq++;
    t32[9] = (unsigned)cid | 0xa000U | ((unsigned)(setq & 1U) << 16) | ((unsigned)s << 24);
    td[0] = fd->dma_pa + 0x4000U + ti * 0x1000U;
    td[1] = 0x40000000U | ((tot & 0x3fffU) << 16);
    td[2] = td[3] = 0U;
    __asm__ volatile("dsb sy" ::: "memory");
    fd->txi = (ti + 1U) & 15U;
    wr32(fd->wf + 0x1418U, fd->txi);
    return s;
}

__attribute__((noinline)) static int fwdl_cmd(unsigned char cid, const unsigned *pay32, unsigned pay_len)
{
    struct chopin_wifi_state *fd = &g_fd;
    unsigned long wf = fd->wf;
    volatile unsigned char *dma = fd->dma;
    unsigned s = tx16_kick(cid, 0U, cid ? 2U : 3U, (const unsigned char *)pay32, pay_len);

    unsigned long long ts = cnt_now(), dt = us_to_ticks(400000U);
    unsigned hit;
    for (;;) {
        for (hit = 0U; hit < 2U; ++hit) {
            if (rd32(wf + 0x050cU + (hit << 12)) != (fd->rxi[hit] & (hit ? 63U : SOC3_RX0_MASK)))
                goto got_rx;
        }
        if ((cnt_now() - ts) >= dt)
            return -10;
        udelay_cnt(20U);
    }
got_rx:
    __asm__ volatile("dsb sy" ::: "memory");
    unsigned ri = fd->rxi[hit] & (hit ? 63U : SOC3_RX0_MASK);
    unsigned rdoff = 0x1000U * (hit + 1U), rboff = hit ? 0x40000U : SOC3_RX0_BUF_OFF;
    volatile unsigned *rdm = (volatile unsigned *)(void *)(dma + rdoff + ri * 16U);
    const volatile unsigned char *rb = dma + rboff + ri * 0x1000U;
    if (!(rdm[1] & 0x80000000U))
        return -11;
    const volatile unsigned char *ev = rb + 24U;
    fd->eh0 = le32_at(rb);
    fd->eh1 = le32_at(ev + 4U);
    unsigned ev_eid = ev[4], ev_seq = ev[5], ev_st = ev[8];
    wfdma_recycle_rx(fd, hit, ri);
    fd->ev++;
    if (ev_eid != 1U || ev_seq != s || ev_st != 0U)
        return -20 - (int)ev_st;
    return 0;
}

__attribute__((noinline)) static int rt_cmd(unsigned char cid, unsigned char setq,
                                            const unsigned char *pay, unsigned pay_len,
                                            unsigned char want_eid, unsigned char *resp, unsigned resp_cap)
{
    struct chopin_wifi_state *fd = &g_fd;
    unsigned long wf = fd->wf;
    volatile unsigned char *dma = fd->dma;
    /* A command that timed out may still own the previous ring entry. */
    if (poll_reg(wf + 0x141cU, 0xfffU, fd->txi, 1, 20000U, NULL))
        return -10;
    (void)tx16_kick(cid, setq, 2U, pay, pay_len);
    if (!want_eid)
        return poll_reg(wf + 0x141cU, 0xfffU, fd->txi, 1, 100000U, NULL) ? -10 : 0;

    unsigned long long ts = cnt_now(), dt = us_to_ticks(want_eid == 0x05U ? 3500000U : 500000U);
    while ((cnt_now() - ts) < dt) {
        if (rd32(wf + 0x150cU) != (fd->rxi[1] & 63U)) {
            __asm__ volatile("dsb sy" ::: "memory");
            unsigned ri = fd->rxi[1] & 63U;
            const volatile unsigned char *rb = dma + 0x40000U + ri * 0x1000U;
            unsigned rxd0 = le32_at(rb);
            const volatile unsigned char *ev = rb + 24U;
            unsigned eid = ev[4];
            if ((want_eid == 0x05U || ((rxd0 >> 27) & 0x1fU) == 7U) && eid == want_eid) {
                fd->eh0 = rxd0;
                fd->eh1 = le32_at(ev + 4U);
                if (resp && resp_cap) {
                    for (unsigned k = 0; k < resp_cap; ++k)
                        resp[k] = ev[k];
                }
                wfdma_recycle_rx(fd, 1U, ri);
                return 0;
            }
            fd->rt_ev0 = (fd->rt_ev0 << 8) | (eid & 0xffU);
            wfdma_recycle_rx(fd, 1U, ri);
        }
        udelay_cnt(50U);
    }
    return -12;
}

__attribute__((noinline)) static int try_parse_beacon_at(const volatile unsigned char *rb, unsigned off,
                                                         unsigned blen, unsigned ch_hint, int rssi,
                                                         struct lk_wifi_bss *out)
{
    if (off + 38U > blen)
        return -1;
    unsigned fc0 = rb[off], fc1 = rb[off + 1U];
    if ((fc0 != 0x80U && fc0 != 0x50U) || (fc1 & 0x47U) != 0U)
        return -1;
    if (rb[off + 16U] & 1U)
        return -1;
    unsigned bany = 0;
    for (unsigned k = 0; k < 6U; ++k)
        bany |= rb[off + 16U + k];
    if (!bany)
        return -1;

    unsigned flen = blen - off;
    struct lk_wifi_bss b;
    memset(&b, 0, sizeof(b));
    b.channel = (ch_hint >= 1U && ch_hint <= 165U) ? ch_hint : 0U;
    b.rssi = rssi;
    b.interval = (unsigned short)le16_at(rb + off + 32U);
    b.capability = (unsigned short)le16_at(rb + off + 34U);
    for (unsigned k = 0; k < 6U; ++k)
        b.bssid[k] = rb[off + 16U + k];

    unsigned at = 36U, got_ssid = 0, ie_cnt = 0;
    while (at + 2U <= flen) {
        unsigned id = rb[off + at], len = rb[off + at + 1U];
        if (len > flen - at - 2U)
            break;
        const volatile unsigned char *v = rb + off + at + 2U;
        if (id == 0U && !got_ssid) {
            if (len > 32U)
                return -1;
            got_ssid = 1U;
            b.ssid_bytes = len;
            for (unsigned k = 0; k < len; ++k)
                b.ssid[k] = v[k];
        } else if (id == 3U && len == 1U && v[0] >= 1U && v[0] <= 14U) {
            b.channel = v[0];
        } else if (id == 61U && len >= 1U && v[0] >= 1U && v[0] <= 165U) {
            b.channel = v[0];
        } else if (id == 1U || id == 50U) {
            for (unsigned k = 0; k < len && b.rate_count < 15U; ++k)
                b.rates[b.rate_count++] = (unsigned char)(v[k] & 0x7fU);
        }
        if (len + 2U <= LK_WIFI_SCAN_IE_MAX - b.ie_bytes) {
            for (unsigned k = 0; k < len + 2U; ++k)
                b.ies[b.ie_bytes + k] = rb[off + at + k];
            b.ie_bytes += len + 2U;
        }
        at += len + 2U;
        ie_cnt++;
    }
    if (!got_ssid || !ie_cnt || !b.channel || b.channel > 165U)
        return -1;
    *out = b;
    return 0;
}

/* Set by the stock SoC3.0 driver's asicConnac2xCapInit. */
enum {
    SOC3_RX_SW_TYPE_MASK = 0x380fU,
    SOC3_RX_SW_EVENT = 0x3800U,
    SOC3_RX_SW_FRAME = 0x3801U,
};

static void soc3_handle_sta_rx(struct chopin_wifi_state *fd, const volatile unsigned char *rb);

static unsigned mono_ms(void)
{
    unsigned long long tpm = us_to_ticks(1000U);
    return tpm ? (unsigned)(cnt_now() / tpm) : 0U;
}

__attribute__((noinline)) static void handle_rx_80211(struct chopin_wifi_state *fd,
                                                      const volatile unsigned char *rb, unsigned qtag)
{
    unsigned rxd0 = le32_at(rb);
    unsigned rxd2 = le32_at(rb + 8U);
    unsigned blen = rxd0 & 0xffffU;
    if (!fd->rt_r0) {
        fd->rt_r0h = (rxd0 & 0x0fffffffU) | (qtag << 28);
        fd->wf0_glo = le32_at(rb + 24U);
        fd->wf0_int = le32_at(rb + 32U);
        fd->wf0_idx = le32_at(rb + 36U);
    }
    fd->rt_r0++;
    if (fd->sta.phase >= LK_WIFI_STA_AUTH && fd->sta.phase <= LK_WIFI_STA_RUN)
        soc3_handle_sta_rx(fd, rb);
    if (!fd->scan_active && fd->sta.phase == LK_WIFI_STA_RUN)
        return;
    if (blen < 60U || blen > 2400U)
        return;

    /* Chopin Connac2x RXD v2: G4, G1, G2, G3, G5. RCPI0/1 are
     * the first two bytes of the second word of G3. */
    unsigned gv = (le32_at(rb + 4U) >> 11) & 0x1fU;
    unsigned ho = (rxd2 >> 13) & 6U;
    unsigned ch_hint = rb[13];
    unsigned off_g3 = 24U + ((gv & 8U) ? 16U : 0U) + ((gv & 1U) ? 16U : 0U) +
                      ((gv & 2U) ? 8U : 0U);
    int rssi = -55;
    unsigned measured = 0U;
    if ((gv & 4U) && off_g3 + 8U <= blen) {
        unsigned rcpi = rb[off_g3 + 4U];
        if (!rcpi || rcpi > 220U)
            rcpi = rb[off_g3 + 5U];
        if (rcpi && rcpi <= 220U) {
            rssi = (int)(rcpi >> 1) - 110;
            measured = 1U;
        }
    }
    unsigned hdr = off_g3 + ((gv & 4U) ? 8U : 0U) + ((gv & 16U) ? 72U : 0U) + ho;

    struct lk_wifi_bss bss;
    int ok = try_parse_beacon_at(rb, hdr, blen, ch_hint, rssi, &bss);
    if (ok != 0) {
        for (unsigned off = 16U; off <= 160U && off + 38U < blen; off += 2U) {
            if (try_parse_beacon_at(rb, off, blen, ch_hint, rssi, &bss) == 0) {
                fd->scan_fallback++;
                ok = 0;
                break;
            }
        }
    }
    if (ok == 0) {
        fd->rt_bcn++;
        fd->scan_received++;
        fd->scan_measured += measured;
        if (bss.channel <= 14U) fd->scan_2g++;
        else fd->scan_5g++;
        if (bss.ssid_bytes && !fd->rt_ssid[0]) {
            unsigned cp = bss.ssid_bytes < 20U ? bss.ssid_bytes : 20U;
            memcpy(fd->rt_ssid, bss.ssid, cp);
            fd->rt_ssid[cp] = 0;
        }
        if (fd->scan_ios && bss.ssid_bytes)
            yukino_wifi_network_scan_bss(&bss);
    }
}

__attribute__((noinline)) static int start_scan_v2(struct chopin_wifi_state *fd, unsigned ios_notify)
{
    for (unsigned k = 0; k < 0x4a4U; ++k)
        g_rt_buf[k] = 0U;
    fd->scan_seq++;
    if (!fd->scan_seq)
        fd->scan_seq = 1U;
    g_rt_buf[0] = fd->scan_seq;
    g_rt_buf[1] = 0U;       /* ucBssIndex = 0 */
    g_rt_buf[2] = 0U;       /* passive scan (172 proven: 12-13 APs, 30-39 frames) */
    g_rt_buf[3] = 1U;       /* wildcard SSID */
    g_rt_buf[7] = 1U;       /* ucVersion = 1 */
    unsigned dwell = (fd->sta.phase == LK_WIFI_STA_RUN) ? 30U : 115U;
    g_rt_buf[154] = (unsigned char)dwell;   /* u2ChannelDwellTime */
    g_rt_buf[156] = 0U;                     /* u2TimeoutValue = 0 */
    g_rt_buf[828] = (unsigned char)dwell;   /* u2ChannelMinDwellTime */
    g_rt_buf[158] = 4U;     /* SCAN_CHANNEL_SPECIFIED */
    static const unsigned char chs[26][2] = {
        {1,1},{1,2},{1,3},{1,4},{1,5},{1,6},{1,7},{1,8},{1,9},{1,10},{1,11},{1,12},{1,13},
        {2,36},{2,40},{2,44},{2,48},{2,52},{2,56},{2,60},{2,64},{2,149},{2,153},{2,157},{2,161},{2,165}
    };
    unsigned char req_mask[32];
    if (ios_notify)
        yukino_wifi_network_scan_channels(req_mask);
    else
        memset(req_mask, 0xff, sizeof(req_mask));
    unsigned n_ch = 0U;
    for (unsigned pass = 0; pass < 2U && !n_ch; ++pass) {
        for (unsigned ch = 0; ch < 26U; ++ch) {
            unsigned cnum = chs[ch][1];
            if (pass || (req_mask[cnum / 8U] & (1U << (cnum % 8U)))) {
                g_rt_buf[160U + n_ch * 2U] = chs[ch][0];
                g_rt_buf[161U + n_ch * 2U] = (unsigned char)cnum;
                n_ch++;
            }
        }
    }
    g_rt_buf[159] = (unsigned char)n_ch;
    for (unsigned k = 0; k < 6U; ++k)
        g_rt_buf[1112U + k] = 0xffU;

    int rc = rt_cmd(0x03U, 1U, g_rt_buf, 0x4a4U, 0U, NULL, 0U);
    if (rc == 0) {
        fd->scan_active = 1U;
        fd->scan_ios = ios_notify;
        fd->scan_received = 0U;
        fd->scan_fallback = fd->scan_measured = fd->scan_2g = fd->scan_5g = 0U;
        fd->scan_ts = cnt_now();
    }
    return rc;
}

/* The grant is for AIS BSS 0. Ignore late grants from other requests. */
static void soc3_join_grant(struct chopin_wifi_state *fd, const volatile unsigned char *rb)
{
    if (fd->sta.phase != LK_WIFI_STA_CONFIG || !fd->ch_tok || fd->ch_granted)
        return;
    unsigned len = le16_at(rb);
    if (len < 52U || len > 4096U || le16_at(rb + 24U) < 28U ||
        le16_at(rb + 24U) > len - 24U) {
        fd->sta.channel_grant = 7U;
        return;
    }
    const volatile unsigned char *g = rb + 36U;
    if (g[0]) { fd->sta.channel_grant = 2U; return; }
    if (g[1] != fd->ch_tok) { fd->sta.channel_grant = 3U; return; }
    fd->sta.channel_firmware_status = g[2];
    if (g[2]) { fd->sta.channel_grant = 4U; return; }
    if (g[3] != fd->sta_ch) { fd->sta.channel_grant = 5U; return; }
    if (g[5] != (fd->sta_ch <= 14U ? 1U : 2U)) { fd->sta.channel_grant = 6U; return; }
    fd->sta.channel_grant = 1U;
    fd->ch_granted = 1U;
}

/* apucTxResultStr[5] in the Chopin module is FLUSHED. Only a matching
 * completion with no air attempt can request a channel refresh. */
static void soc3_auth_done(struct chopin_wifi_state *fd, unsigned dw0, unsigned dw1)
{
    if (fd->sta.phase != LK_WIFI_STA_AUTH || !fd->auth_pending ||
        (dw0 & 0xffU) != fd->sta.tx_pid || (dw1 & 0xffU) != 5U)
        return;
    fd->auth_pending = 0U;
    fd->sta.tx_done++;
    fd->sta.tx_status = (dw0 >> 8) & 0xffU;
    fd->auth_flushed = fd->sta.tx_status == 5U && (dw0 >> 16) == 0xffffU &&
                       ((dw1 >> 8) & 0xffU) == 0U;
}

__attribute__((noinline)) static void soc3_consume_txfd(struct chopin_wifi_state *fd, const volatile unsigned char *rb)
{
    unsigned blen = le32_at(rb) & 0xffffU;
    if (blen < 12U || blen > 4096U) return;
    unsigned ver = rb[6] & 7U;
    unsigned cnt = le16_at(rb + 2U) & ((ver == 3U) ? 0x3ffU : 0x7fU);
    unsigned max_w = (ver == 0U) ? ((blen - 8U) >> 1) : ((blen - 8U) >> 2);
    unsigned n = (ver == 3U) ? max_w : (cnt < max_w ? cnt : max_w);
    for (unsigned i = 0U; i < n; ++i) {
        unsigned id = 0U;
        if (ver == 0U) {
            id = le16_at(rb + 8U + i * 2U) & 0x7fffU;
        } else {
            unsigned w = le32_at(rb + 8U + i * 4U);
            if (ver == 3U) {
                if (w & 0x80000000U) continue;
                id = (w >> 16) & 0x7ffU;
            } else {
                id = w & 0x7fffU;
            }
        }
        if (id >= 1U && id <= SOC3_TX0_CNT) {
            unsigned slot = id - 1U;
            if (fd->tx_busy[slot >> 6] & (1ULL << (slot & 63U))) {
                fd->tx_busy[slot >> 6] &= ~(1ULL << (slot & 63U));
                fd->txfd_freed++;
            }
        }
    }
}

__attribute__((noinline)) static void soc3_drain_txfd(struct chopin_wifi_state *fd)
{
    for (unsigned i = 0U; i < SOC3_RX2_CNT; ++i) {
        unsigned cur = fd->rx_ex[1] & (SOC3_RX2_CNT - 1U);
        if (rd32(fd->wf + 0x052cU) == cur) break;
        __asm__ volatile("dsb sy" ::: "memory");
        soc3_consume_txfd(fd, fd->dma + SOC3_RX2_BUF_OFF + cur * 0x1000U);
        wfdma_recycle_rx_ex(fd, 2U, cur);
    }
}

__attribute__((noinline, minsize)) static void soc3_rearm_wfdma0(struct chopin_wifi_state *fd)
{
    unsigned long wf = fd->wf;
    wr32(wf + 0x0208U, rd32(wf + 0x0208U) & ~5U);
    udelay_cnt(500U);
    wr32(wf + 0x0280U, ~0U);
    soc3_init_wfdma0_rx_descs(fd);
    wr32(wf + 0x0500U, fd->dma_pa + 0x1000U);
    wr32(wf + 0x0508U, SOC3_RX0_CNT - 1U);
    wr32(wf + 0x0504U, SOC3_RX0_CNT);
    for (unsigned q = 0; q < 3U; ++q) {
        unsigned ro = 0x0510U + q * 0x10U;
        unsigned cnt = soc3_rxex_cnt[q];
        wr32(wf + ro, fd->dma_pa + soc3_rxex_desc[q]);
        wr32(wf + ro + 8U, cnt - 1U);
        wr32(wf + ro + 4U, cnt);
    }
    for (unsigned q = 0; q < 4U; ++q)
        wr32(wf + 0x0680U + q * 4U, (q << 22) | 4U);
    wr32(wf + 0x0298U, rd32(wf + 0x0298U) | 0xf0U);
    wr32(wf + 0x0228U, 0xfU);
    wr32(wf + 0x0208U, rd32(wf + 0x0208U) | 0x50209075U);
    rmw32(fd->va[13] + 0x0120U, 0U, 2U);
    fd->rxi[0] = 0U;
    fd->rx_ex[0] = fd->rx_ex[1] = fd->rx_ex[2] = 0U;
    memset(fd->tx_busy, 0, sizeof(fd->tx_busy));
    fd->tx_full_ms = 0U;
}

__attribute__((noinline)) static unsigned drain_rx_rings(struct chopin_wifi_state *fd, unsigned budget)
{
    unsigned work = 0;
    for (unsigned iter = 0; iter < budget; ++iter) {
        int got = 0;
        for (unsigned q = 0; q < 4U; ++q) {
            unsigned cur = (q == 0U) ? (fd->rxi[0] & SOC3_RX0_MASK) : (fd->rx_ex[q - 1U] & (soc3_rxex_cnt[q - 1U] - 1U));
            if (rd32(fd->wf + 0x050cU + q * 0x10U) != cur) {
                __asm__ volatile("dsb sy" ::: "memory");
                unsigned bbase = (q == 0U) ? SOC3_RX0_BUF_OFF : soc3_rxex_buf[q - 1U];
                const volatile unsigned char *rb = fd->dma + bbase + cur * 0x1000U;
                if (q == 2U) {
                    soc3_consume_txfd(fd, rb);
                } else {
                    handle_rx_80211(fd, rb, q);
                }
                if (q == 0U)
                    wfdma_recycle_rx(fd, 0U, cur);
                else
                    wfdma_recycle_rx_ex(fd, q, cur);
                got = 1;
                work++;
            }
        }
        if (rd32(fd->wf + 0x150cU) != (fd->rxi[1] & 63U)) {
            __asm__ volatile("dsb sy" ::: "memory");
            unsigned ri = fd->rxi[1] & 63U;
            const volatile unsigned char *rb = fd->dma + 0x40000U + ri * 0x1000U;
            unsigned rxd0 = le32_at(rb);
            unsigned sw_type = (rxd0 >> 16) & SOC3_RX_SW_TYPE_MASK;
            fd->rt_r1++;
            if (sw_type == SOC3_RX_SW_EVENT) {
                unsigned eid = rb[28];
                fd->rt_ev1 = (fd->rt_ev1 << 8) | (eid & 0xffU);
                if (fd->sta.phase == LK_WIFI_STA_CONFIG || fd->sta.phase == LK_WIFI_STA_AUTH || fd->sta.phase == LK_WIFI_STA_ASSOC) {
                    if (eid == 0x0fU) {
                        unsigned rx_len = rxd0 & 0xffffU;
                        if (rx_len > 0x1000U) rx_len = 0x1000U;
                        unsigned ev_len = (rx_len >= 28U) ? (le32_at(rb + 24U) & 0xffffU) : 0U;
                        if (rx_len >= 68U && ev_len >= 44U && ev_len <= rx_len - 24U)
                            soc3_auth_done(fd, le32_at(rb + 36U), le32_at(rb + 40U));
                    }
                } else if (fd->sta.phase == LK_WIFI_STA_RUN &&
                           (eid == 0x11U || eid == 0x13U || eid == 0x15U || eid == 0x18U)) {
                    unsigned eidx = (eid == 0x11U) ? 0U : (eid == 0x13U) ? 1U : (eid == 0x15U) ? 2U : 3U;
                    fd->run_ev_tot[eidx]++;
                    unsigned rx_len = rxd0 & 0xffffU;
                    if (rx_len > 0x1000U) rx_len = 0x1000U;
                    unsigned ev_len = (rx_len >= 28U) ? (le32_at(rb + 24U) & 0xffffU) : 0U;
                    unsigned eff_len = rx_len;
                    if (ev_len >= 12U && (24U + ev_len) < eff_len) eff_len = 24U + ev_len;
                    unsigned w[4] = {0U, 0U, 0U, 0U};
                    for (unsigned wi = 0U; wi < 4U; ++wi) {
                        if (36U + wi * 4U + 4U <= eff_len) w[wi] = le32_at(rb + 36U + wi * 4U);
                        else break;
                    }
                    if (eid == 0x11U) fd->bss_absent_flag = (w[0] >> 8) & 0xffU;
                    if (fd->run_ev_log[eidx] < 8U) {
                        fd->run_ev_log[eidx]++;
                        unsigned tms = mono_ms();
                        IOLog("YW:rev t=%u dt=%u e=%02x c=%u rl=%u el=%u %08x %08x %08x %08x\n",
                              tms, fd->run_ms ? (tms - fd->run_ms) : 0U, eid, fd->run_ev_tot[eidx],
                              rx_len, ev_len, w[0], w[1], w[2], w[3]);
                    }
                }
                if (eid == 0x0dU) {
                    const volatile unsigned char *sp = rb + 36U;
                    fd->eh0 = le32_at(sp + 4U);
                    fd->eh1 = le32_at(sp + 8U);
                    unsigned nc = sp[16];
                    if (nc > 24U)
                        nc = 24U;
                    fd->phy_idle = (unsigned)sp[84] | ((unsigned)sp[85] << 8);
                    fd->phy_idle5 = (unsigned)sp[92] | ((unsigned)sp[93] << 8);
                    fd->phy_idle11 = (unsigned)sp[104] | ((unsigned)sp[105] << 8);
                    unsigned mds = 0;
                    for (unsigned k = 0; k < nc; ++k)
                        mds += sp[276U + k];
                    unsigned ms = (unsigned)(((cnt_now() - fd->scan_ts) * 1000ULL) / us_to_ticks(1000000U));
                    fd->phy_md = ((nc & 0xffU) << 24) | ((ms & 0xfffU) << 12) | (mds & 0xfffU);
                    if (fd->scan_active) {
                        unsigned ios = fd->scan_ios;
                        unsigned recv = fd->scan_received;
                        fd->scan_active = 0U;
                        fd->scan_ios = 0U;
                        if (ios) {
                            if (recv == 0U && sp[4] >= 10U) {
                                IOLog("YW:scn0 w0=%x r0=%u/%u/%u r2=%u/%u/%u t0=%u/%u dm=%x afe=%x ev=%x ph=%u\n",
                                      rd32(fd->wf + 0x0208U), fd->rxi[0] & SOC3_RX0_MASK,
                                      rd32(fd->wf + 0x0508U), rd32(fd->wf + 0x050cU),
                                      fd->rx_ex[1] & (SOC3_RX2_CNT - 1U),
                                      rd32(fd->wf + 0x0528U), rd32(fd->wf + 0x052cU),
                                      fd->dtxi, rd32(fd->wf + 0x130cU),
                                      rd32(fd->va[13] + 0x0120U), rd32(fd->va[5] + 0x3008U),
                                      fd->rt_ev1, fd->sta.phase);
                                soc3_rearm_wfdma0(fd);
                                if (fd->sta.phase == LK_WIFI_STA_DOWN || fd->sta.phase == LK_WIFI_STA_FAILED) {
                                    static const unsigned char c0a_r[68] = { 0x2fU };
                                    (void)rt_cmd(0x05U, 1U, NULL, 8U, 0U, NULL, 0U);
                                    (void)rt_cmd(0x0aU, 1U, c0a_r, 68U, 0U, NULL, 0U);
                                }
                            }
                            yukino_wifi_network_scan_complete(0, sp[4], recv);
                        }
                    }
                } else if (eid == 0x10U) {
                    soc3_join_grant(fd, rb);
                } else if (eid != 0x07U) {
                    handle_rx_80211(fd, rb, 5U);
                }
            } else {
                handle_rx_80211(fd, rb, 5U);
            }
            wfdma_recycle_rx(fd, 1U, ri);
            got = 1;
            work++;
        }
        if (!got)
            break;
    }
    return work;
}

static unsigned char *rt_zero(unsigned n);

__attribute__((noinline)) static void soc3_rt_init(void)
{
    struct chopin_wifi_state *fd = &g_fd;
    fd->seq = 1U;
    fd->rt_cap = -99;
    fd->rt_sc = -99;

    /* 0. Re-arm WFDMA0 RX0..3 after WM FW boot (exact halWpdmaInitRxRing order after RST_DRX_PTR) */
    {
        unsigned long wf = fd->wf;
        soc3_rearm_wfdma0(fd);

        /* 0a. mt6885DmashdlInit (rMT6885DmashdlCfg @ 0x7c026000 = wf + 0x2000):
         * PLE pkt max=1, refill enabled for groups 0..2 (active-low bits 16..18),
         * groups 0..2 max=0x15d/min=0x10, Q_IDX=0x10 (Mgmt) -> group 0. */
        rmw32(wf + 0x201cU, 0x00000fffU, 1U);
        rmw32(wf + 0x2010U, 0xffff0000U, 0xfff80000U);
        for (unsigned g = 0U; g < 16U; ++g)
            rmw32(wf + 0x2020U + g * 4U, 0x0fff0fffU, g < 3U ? 0x015d0010U : 0U);
        wr32(wf + 0x20d0U, 0x21112000U);
        wr32(wf + 0x20d4U, 0x21112000U);
        wr32(wf + 0x20d8U, 0x11111000U);
        wr32(wf + 0x20dcU, 0x11111000U);
        wr32(wf + 0x20b0U, 0x76543210U);
        wr32(wf + 0x20b4U, 0xfedcba98U);
        rmw32(wf + 0x200cU, 1U << 16, 0U);
        rmw32(wf + 0x2008U, 0x00ffffffU, (3U << 16) | 7U);
    }

    /* 0b. Normal-mode precal (CMD 0x08) omitted: times out 3.5s without NVRAM */

    /* 1. CMD_ID_BASIC_CONFIG (0x02, Set, 12B, u2CtrlFlag=1) */
    static const unsigned char c02[12] = { [4] = 1U };
    (void)rt_cmd(0x02U, 1U, c02, 12U, 0U, NULL, 0U);

    /* 2. CMD_ID_GET_NIC_CAPABILITY (0x80, Query, 0B) + V2 (0x8a, Query, 0B) */
    unsigned char *cap = g_rt_buf;
    fd->rt_cap = rt_cmd(0x80U, 0U, NULL, 0U, 0x01U, cap, 128U);
    if (fd->rt_cap == 0) {
        fd->rt_id = le32_at(cap + 12U);
        if (!fd->rt_id)
            fd->rt_id = le32_at(cap + 16U);
        memcpy(fd->rt_mac, cap + 20U, 6U);
    }
    (void)rt_cmd(0x8aU, 0U, NULL, 0U, 0x01U, cap, 128U);
    if (!fd->rt_id)
        fd->rt_id = le32_at(cap + 12U);
    if (!(fd->rt_mac[0] | fd->rt_mac[1] | fd->rt_mac[2] | fd->rt_mac[3] | fd->rt_mac[4] | fd->rt_mac[5])) {
        static const unsigned char def_mac[6] = {0x02, 0x0c, 0x43, 0x68, 0x93, 0x01};
        memcpy(fd->rt_mac, def_mac, 6U);
    }

    /* 2a2. CMD_ID_SET_GET_WIFI_CFG (0x70, Set, 284B): coexBwcIsoCtrl 17 + coexBwcFixMode 0 0 + CoexFddSupport 1 */
    {
        static const struct { unsigned char type; const char *k; unsigned char kl; const char *v; unsigned char vl; } cfgs[3] = {
            {1U, "coexBwcIsoCtrl", 14U, "17", 2U},
            {1U, "coexBwcFixMode", 14U, "0 0", 3U},
            {0U, "CoexFddSupport", 14U, "1", 1U},
        };
        for (unsigned ci = 0; ci < 3U; ++ci) {
            unsigned char *cfg = rt_zero(284U);
            put32(cfg + 0U, 1U);
            put32(cfg + 4U, 0U);
            cfg[8] = 1U;
            put16(cfg + 10U, 68U);
            cfg[12] = cfgs[ci].type;
            cfg[13] = cfgs[ci].kl;
            cfg[14] = cfgs[ci].vl;
            memcpy(cfg + 16U, cfgs[ci].k, cfgs[ci].kl);
            memcpy(cfg + 48U, cfgs[ci].v, cfgs[ci].vl);
            (void)rt_cmd(0x70U, 1U, cfg, 284U, 0U, NULL, 0U);
        }
    }

    /* 2b. CMD_ID_SET_DOMAIN_INFO (0x0f, Set, 56B): US (0x5553), 2.4G ch 1..13 + 5G ch 36..48, 149..165 */
    static const unsigned char dom[56] = {
        [0] = 'S', [1] = 'U',
        [4] = 0x51U, [5] = 1U, [6] = 1U, [7] = 1U, [8] = 13U,
        [12] = 0x73U, [13] = 2U, [14] = 4U, [15] = 36U, [16] = 4U,
        [20] = 0x7dU, [21] = 2U, [22] = 4U, [23] = 149U, [24] = 5U,
        [52] = 1U, [53] = 1U,
    };
    (void)rt_cmd(0x0fU, 1U, dom, 56U, 0U, NULL, 0U);

    /* 2c. nicActivateNetworkEx (0x11, Set, 12B): activate AIS BSS 0 */
    unsigned char *b = rt_zero(12U);
    b[1] = 1U;
    memcpy(b + 4U, fd->rt_mac, 6U);
    b[10] = 4U;
    (void)rt_cmd(0x11U, 1U, b, 12U, 0U, NULL, 0U);

    /* 2c2. CMD_ID_POWER_SAVE_MODE (0x05, Set, 8B): BSS 0, CAM (Active, no sleep) */
    (void)rt_cmd(0x05U, 1U, NULL, 8U, 0U, NULL, 0U);

    /* 2d. wlanoidSetPacketFilter (0x0a, Set, 68B) */
    static const unsigned char c0a[68] = { 0x2fU };
    (void)rt_cmd(0x0aU, 1U, c0a, 68U, 0U, NULL, 0U);

    /* 3. Boot verification scan (populates COM3 bcn/ss telemetry before en0 scans) */
    fd->rt_sc = start_scan_v2(fd, 0U);
    if (fd->rt_sc == 0) {
        unsigned long long ts = cnt_now(), dt = us_to_ticks(3500000U);
        while (fd->scan_active && (cnt_now() - ts) < dt) {
            if (!drain_rx_rings(fd, 64U))
                udelay_cnt(100U);
        }
        fd->scan_active = 0U;
    }
}

__attribute__((noinline)) static int soc3_wfdma_fwdl(const unsigned long *va, volatile unsigned char *emi0,
                                                     unsigned long long emi0_sz, volatile unsigned char *dma,
                                                     unsigned dma_pa, const volatile unsigned char *fw,
                                                     unsigned long long fw_sz)
{
    struct chopin_wifi_state *fd = &g_fd;
    unsigned long wf = va[6];
    fd->wf = wf;
    fd->dma = dma;
    fd->dma_pa = dma_pa;
    fd->txi = 0U;
    fd->rxi[0] = fd->rxi[1] = 0U;
    fd->rx_ex[0] = fd->rx_ex[1] = fd->rx_ex[2] = 0U;
    fd->seq = 1U;
    fd->st = 1U;
    fd->err = -99;

    static struct conn_op seq_lp[] = {
        {9, 2, 0x2050U, 1U,          1U},
        {5, 0, 0x3008U, ~(1U << 20), 0U},
        {5, 0, 0x3008U, ~(1U << 21), 0U},
        {9, 1, 0x2250U, 0U,          1U},
        {8, 0, 0x01a4U, ~1U,         0U},
        {8, 1, 0x0018U, 0U,          1U},
        {6, 1, 0x11f4U, 0U,          0xffffU},
        {8, 1, 0x0010U, 0U,          2U},
        {8, 3, 0U,      0U,          1000U},
        {8, 1, 0x0010U, 0U,          2U},
    };
    int e = run_ops(va, seq_lp, 10U, 99U, NULL, -1);
    if (!e && poll_reg(va[8] + 0x0010U, 4U, 0U, 1, 300000U, NULL))
        e = -2;
    if (e)
        goto done;

    static struct conn_op seq_dma0[] = {
        {6, 0, 0x3500U, ~0U,      0x800U},
        {6, 2, 0x0208U, 0xaU,     0U},
        {6, 2, 0x1208U, 0xaU,     0U},
        {6, 0, 0x0208U, ~5U,      0U},
        {6, 0, 0x1208U, ~5U,      0U},
        {6, 2, 0x0208U, 0xaU,     0U},
        {6, 2, 0x1208U, 0xaU,     0U},
        {6, 0, 0x0208U, ~0x8000U, 0U},
        {6, 0, 0x1208U, ~0x8000U, 0U},
    };
    e = run_ops(va, seq_dma0, 9U, 99U, NULL, -10);
    if (e)
        goto done;

    static unsigned short zb[4] = {0x0300U, 0x1300U, 0x0500U, 0x1500U};
    for (unsigned r = 0; r < 4U; ++r)
        io_zero((volatile unsigned char *)(wf + zb[r]), (r < 2U ? 22U : 12U) * 16U);

    io_zero(dma, 0x4000U);
    {
        volatile unsigned *rxd1 = (volatile unsigned *)(void *)(dma + 0x2000U);
        for (unsigned i = 0; i < 64U; ++i) {
            rxd1[i * 4U] = dma_pa + 0x40000U + i * 0x1000U;
            rxd1[i * 4U + 1U] = 4096U << 16;
        }
    }
    soc3_init_wfdma0_rx_descs(fd);

    static unsigned short roff[3] = {0x1410U, 0x0500U, 0x1500U};
    for (unsigned r = 0; r < 3U; ++r) {
        unsigned cnt = (r == 2U) ? 64U : ((r == 1U) ? SOC3_RX0_CNT : 16U);
        wr32(wf + roff[r], dma_pa + r * 0x1000U);
        wr32(wf + roff[r] + 4U, cnt);
        wr32(wf + roff[r] + 8U, r ? (cnt - 1U) : 0U);
    }
    for (unsigned q = 0; q < 3U; ++q) {
        unsigned ro = 0x0510U + q * 0x10U;
        unsigned cnt = soc3_rxex_cnt[q];
        wr32(wf + ro, dma_pa + soc3_rxex_desc[q]);
        wr32(wf + ro + 4U, cnt);
        wr32(wf + ro + 8U, cnt - 1U);
    }

    io_zero(dma + 0x24000U, SOC3_TX0_CNT * 16U);
    wr32(wf + 0x1300U, dma_pa + 0x24000U);
    wr32(wf + 0x1304U, SOC3_TX0_CNT);
    wr32(wf + 0x1308U, 0U);
    fd->dtxi = 0U;

    static struct conn_op seq_dma1[] = {
        {6, 1, 0x0680U, 0U, (0U<<22)|4U},  {6, 1, 0x0684U, 0U, (1U<<22)|4U},
        {6, 1, 0x0688U, 0U, (2U<<22)|4U},  {6, 1, 0x068cU, 0U, (3U<<22)|4U},
        {6, 1, 0x0690U, 0U, (4U<<22)|4U},  {6, 1, 0x0694U, 0U, (5U<<22)|4U},
        {6, 1, 0x0698U, 0U, (6U<<22)|4U},  {6, 1, 0x069cU, 0U, (7U<<22)|4U},
        {6, 1, 0x1680U, 0U, (8U<<22)|4U},  {6, 1, 0x1684U, 0U, (9U<<22)|4U},
        {6, 1, 0x1688U, 0U, (10U<<22)|4U}, {6, 1, 0x1600U, 0U, (11U<<22)|4U},
        {6, 1, 0x1604U, 0U, (12U<<22)|4U}, {6, 1, 0x1608U, 0U, (13U<<22)|4U},
        {6, 1, 0x160cU, 0U, (14U<<22)|4U}, {6, 1, 0x1620U, 0U, (15U<<22)|4U},
        {6, 1, 0x1624U, 0U, (16U<<22)|4U}, {6, 1, 0x1628U, 0U, (17U<<22)|4U},
        {6, 1, 0x162cU, 0U, (18U<<22)|4U}, {6, 1, 0x1640U, 0U, (19U<<22)|4U},
        {6, 1, 0x1644U, 0U, (20U<<22)|4U}, {6, 1, 0x1648U, 0U, (21U<<22)|4U},
        {6, 1, 0x164cU, 0U, (22U<<22)|4U},
        {6, 0, 0x0298U, ~0U,   0xf0U},
        {6, 0, 0x1298U, ~0U,   0x02U},
        {6, 1, 0x020cU, 0U,    ~0U},
        {6, 1, 0x120cU, 0U,    ~0U},
        {6, 1, 0x0280U, 0U,    ~0U},
        {6, 1, 0x1280U, 0U,    ~0U},
        {6, 1, 0x3010U, 0U,    ~0U},
        {6, 0, 0x3500U, ~0U,   0x800U},
        {6, 0, 0x0208U, ~0U,   0x50209075U},
        {6, 0, 0x1208U, ~0U,   0x58209075U},
        {6, 1, 0x0228U, 0U,    0xfU},
        {6, 1, 0x1228U, 0U,    0x2c200071U},
        {13, 0, 0x0120U, ~0U,  2U},
    };
    (void)run_ops(va, seq_dma1, 36U, 99U, NULL, 0);

    fd->st = 2U;
    const volatile unsigned char *pat = NULL, *ram = NULL;
    unsigned pat_sz = 0, ram_sz = 0, start_addr = 0, start_ov = 0;
    if (find_bundle_item(fw, fw_sz, 2U, &pat, &pat_sz) == 0 &&
        pat_sz > 0x1eU && (pat_sz - 0x1eU) <= 0x10000U) {
        dyn_copy(va, 0x00100000U, pat + 0x1eU, pat_sz - 0x1eU);
        unsigned zero = 0U;
        e = fwdl_cmd(0x40U, &zero, 4U);
        if (e) { e -= 50; goto done; }

        /* Chopin wlanPhyAction selects 2 only after restoring saved calibration
         * into EMI. This port does not restore a calibration backup. Use the
         * stock no-backup path (1) with the same four TLVs. */
        for (unsigned k = 0; k < 172U; ++k)
            g_rt_buf[k] = 0U;
        g_rt_buf[0] = 0xaaU; g_rt_buf[1] = 0x89U; g_rt_buf[2] = 0x67U; g_rt_buf[3] = 0x55U;
        g_rt_buf[4] = 4U; g_rt_buf[5] = 1U; g_rt_buf[6] = 0xa4U; g_rt_buf[7] = 0U;
        g_rt_buf[8] = 1U; g_rt_buf[10] = 4U; g_rt_buf[12] = 1U;
        g_rt_buf[20] = 2U; g_rt_buf[22] = 0x68U;
        g_rt_buf[128] = 3U; g_rt_buf[130] = 0x28U;
        unsigned char prsp[32];
        int pe = rt_cmd(0x08U, 0U, g_rt_buf, 172U, 0x05U, prsp, sizeof(prsp));
        if (pe == 0)
            fd->phy_cal = 0x50000000U | ((unsigned)prsp[16] << 16) | ((unsigned)prsp[20] << 8) | prsp[21];
        else
            fd->phy_cal = 0xee000000U | (unsigned)(-pe);
        fd->rt_ev0 = fd->phy_cal;
    }

    if (find_bundle_item(fw, fw_sz, 1U, &ram, &ram_sz) != 0 || ram_sz < 36U) { e = -3; goto done; }
    unsigned n = ram[ram_sz - 34U];
    if (!n || n > 16U || ram_sz < 36U + 40U * n) { e = -4; goto done; }
    fd->total_sec = n;

    fd->st = 3U;
    unsigned off = 0;
    for (unsigned i = 0; i < n; ++i) {
        const volatile unsigned char *r = ram + (ram_sz - 36U - 40U * n) + 40U * i;
        unsigned addr = le32_at(r + 16U), sz = le32_at(r + 20U);
        if (off + sz > ram_sz - 36U - 40U * n) { e = -5; goto done; }
        if (r[24] & 0x20U) {
            start_addr = addr;
            start_ov = 1U;
        }
        if (r[24] & 0x80U) {
            unsigned eoff = addr & 0x00ffffffU;
            if ((unsigned long long)eoff + sz > emi0_sz) { e = -6; goto done; }
            io_copy(emi0 + eoff, ram + off, sz);
            __asm__ volatile("dsb sy" ::: "memory");
        } else {
            if ((r[24] & 1U) || sz > 0x10000U) { e = -7; goto done; }
            dyn_copy(va, addr, ram + off, sz);
        }
        fd->sec++;
        off += sz;
    }

    fd->st = 4U;
    unsigned st_pay[2] = {start_ov, start_addr};
    e = fwdl_cmd(0x41U, st_pay, 8U);
    if (e) { e -= 900; goto done; }

    rmw32(wf + 0x0208U, 1U << 9, 0U);
    if (poll_reg(va[8] + 0x00f0U, 2U, 2U, 1, 1000000U, &fd->sy)) {
        e = -950;
        goto done;
    }
    fd->st = 5U;
    soc3_rt_init();
    e = 0;
done:
    fd->err = e;
    fd->sy = rd32(va[8] + 0x00f0U);
    return e;
}

__attribute__((noinline)) static int rfspi_wait(unsigned long rfspi)
{
    return poll_reg(rfspi, 1U << 5, 0U, 1, 10000U, NULL);
}

__attribute__((noinline)) static int rfspi_rd(const unsigned long *va, unsigned addr, unsigned *out)
{
    unsigned long rfspi = va[5] + 0x4000U;
    if (poll_reg(va[9] + 0x202cU, 1U, 1U, 1, 20000U, NULL))
        return -1;
    int e = rfspi_wait(rfspi);
    if (!e) {
        wr32(rfspi + 0x50U, 0xb000U | (addr & 0xfffU));
        wr32(rfspi + 0x54U, 0U);
        e = rfspi_wait(rfspi);
        if (!e && out)
            *out = rd32(rfspi + 0x58U);
    }
    wr32(va[9] + 0x222cU, 1U);
    return e;
}

__attribute__((noinline)) static int rfspi_wr(const unsigned long *va, unsigned addr, unsigned val)
{
    unsigned long rfspi = va[5] + 0x4000U;
    if (poll_reg(va[9] + 0x202cU, 1U, 1U, 1, 20000U, NULL))
        return -1;
    int e = rfspi_wait(rfspi);
    if (!e) {
        wr32(rfspi + 0x50U, 0xa000U | (addr & 0xfffU));
        wr32(rfspi + 0x54U, val);
        e = rfspi_wait(rfspi);
    }
    wr32(va[9] + 0x222cU, 1U);
    return e;
}

__attribute__((noinline)) static void rfspi_wr_bits(const unsigned long *va, unsigned addr,
                                                  unsigned val, unsigned db, unsigned sb, unsigned w)
{
    unsigned cur = 0, m = (1U << w) - 1U;
    if (rfspi_rd(va, addr, &cur) == 0) {
        cur = (cur & ~(m << db)) | (((val >> sb) & m) << db);
        (void)rfspi_wr(va, addr, cur);
    }
}

__attribute__((noinline)) static int soc3_adie_afe_init(const unsigned long *va, unsigned *aid_out)
{
    unsigned long rgu = va[5], cfg = va[5] + 0x1000U, thm = va[5] + 0x2000U;
    unsigned long afe = va[5] + 0x3000U, rfspi = va[5] + 0x4000U, wt = va[5] + 0x5000U;
    unsigned long sys = va[7], gpio = va[1];

    io_zero((volatile unsigned char *)sys, 0x4000U);
    wr32(sys + 0x2820U, rd32(cfg + 0x818U));
    wr32(sys + 0x2838U, 3U);
    wr32(rgu + 0x38U, 0U);
    wr32(rgu + 0x3cU, 0xffU);
    wr32(rgu + 0x50U, 0U);
    wr32(rgu + 0x54U, 1U);

    static const struct { unsigned short off; unsigned mask, val; } wt_ops[] = {
        {0x70U, 0U,         0x0af40a04U}, {0x74U, 0U,         0x00a00090U},
        {0x78U, 0U,         0x009c008cU}, {0x7cU, 0xfffU,     0x0a08U},
        {0x80U, 0xfffU,     0x0094U},     {0x84U, 0xfffU,     0x002cU},
        {0x88U, 0U,         0x0afc0a0cU}, {0x8cU, 0xfffU,     0x00f0U},
        {0x90U, 0xfffU,     0x00f4U},     {0x94U, 0xfffU,     0x00fcU},
        {0x98U, 0xfffU,     0x00f8U},     {0x04U, 0x1fU,      0x0008U},
        {0x10U, 0xffffU,    0xa03cU},     {0x14U, 0xffffU,    0xa03cU},
        {0x18U, 0xffffU,    0xaa18U},     {0x1cU, 0xffffU,    0xaa18U},
        {0x20U, 0xffffU,    0xa0c8U},     {0x24U, 0xffffU,    0xaa00U},
        {0x28U, 0xffffU,    0xa0b4U},     {0x2cU, 0xffffU,    0xa34cU},
        {0x30U, 0U,         0U},          {0x34U, 0U,         0U},
        {0x38U, 0U,         0x74e0fff5U}, {0x3cU, 0U,         0x76e8fff5U},
        {0x40U, 0U,         0U},          {0x44U, 0U,         0xffffffffU},
        {0x48U, 0U,         0x00000019U}, {0x4cU, 0U,         0x00010400U},
        {0x50U, 0U,         0x57400000U}, {0x54U, 0U,         0x57400000U},
        {0x58U, 0U,         0x44e0fff5U}, {0x5cU, 0U,         0x44e0fff5U},
        {0x60U, 0U,         0x00000001U}, {0x64U, 0U,         0U},
        {0x68U, 0U,         0x00040019U}, {0x6cU, 0U,         0x00410440U},
    };
    for (unsigned i = 0; i < (unsigned)(sizeof(wt_ops) / sizeof(wt_ops[0])); ++i) {
        if (wt_ops[i].mask)
            rmw32(wt + wt_ops[i].off, wt_ops[i].mask, wt_ops[i].val);
        else
            wr32(wt + wt_ops[i].off, wt_ops[i].val);
    }

    wr32(gpio + 0x54U, 0x100000U);
    wr32(gpio + 0x154U, 0x100000U);
    rmw32(gpio + 0x460U, 0x70000U, 0U);
    rmw32(cfg + 0x900U, 0U, 1U);

    unsigned aid = 0;
    if (rfspi_rd(va, 0x2cU, &aid) != 0)
        return -111;
    *aid_out = aid;
    wr32(sys + 0x2800U, aid);

    (void)rfspi_wr(va, 0x64U, 0x7700U);
    (void)rfspi_wr(va, 0xbcU, 0x0021U);
    rmw32(rfspi + 0x0cU, 0x80ffU, 0U);
    wr32(thm + 0x18U, 0x50305a00U);

    unsigned ef = 0;
    if (rfspi_rd(va, 0x108U, &ef) == 0) {
        (void)rfspi_wr(va, 0x108U, ef & ~0x40000000U);
        (void)rfspi_rd(va, 0x108U, &ef);
        (void)rfspi_wr(va, 0x108U, (ef & 0xbc00ff3fU) | 0x40000000U);
        for (unsigned t = 0; t < 70U; ++t) {
            udelay_cnt(30U);
            if (rfspi_rd(va, 0x108U, &ef) == 0 && !(ef & 0x40000000U))
                break;
        }
        if (rfspi_rd(va, 0x108U, &ef) == 0 && (ef & 0x20000000U)) {
            unsigned e0 = 0, e1 = 0, e2 = 0, e3 = 0;
            (void)rfspi_rd(va, 0x130U, &e0); wr32(sys + 0x2804U, e0);
            (void)rfspi_rd(va, 0x134U, &e1); wr32(sys + 0x2808U, e1);
            if (e1 & (1U << 7)) {
                rfspi_wr_bits(va, 0x34U, e1, 12U, 3U, 4U);
                rfspi_wr_bits(va, 0x38U, e1, 23U, 0U, 3U);
            }
            if (e1 & (1U << 15))
                rfspi_wr_bits(va, 0x38U, e1, 26U, 13U, 2U);
            (void)rfspi_rd(va, 0x138U, &e2); wr32(sys + 0x280cU, e2);
            (void)rfspi_rd(va, 0x13cU, &e3); wr32(sys + 0x2810U, e3);
        }
    }

    static const struct { unsigned short r; unsigned v; } rf_w[] = {
        {0x70U, 0x80000000U}, {0x380U, 0x000e8002U}, {0x390U, 0x000e8002U},
        {0xa18U, 0xf6e8fff5U}, {0xa1cU, 0x55555fffU}, {0x384U, 0x00002008U},
        {0x394U, 0x00002008U},
    };
    for (unsigned i = 0; i < 7U; ++i)
        (void)rfspi_wr(va, rf_w[i].r, (rf_w[i].r == 0xa1cU && aid == 0x66358a00U) ? 0xd5555fffU : rf_w[i].v);
    rmw32(gpio + 0x460U, 0x70000U, 0x10000U);

    static const struct { unsigned short o; unsigned v; } afe_w[] = {
        {0x10U, 0U}, {0x18U, 0x144b0160U}, {0x40U, 0x10990c13U}, {0x100U, 0x10990c13U},
        {0x58U, 0xcd258051U}, {0x78U, 0xc5258251U}, {0x94U, 0xc5258251U},
    };
    for (unsigned i = 0; i < 7U; ++i)
        wr32(afe + afe_w[i].o, afe_w[i].v);
    rmw32(afe + 0x00U, 0U, 1U);
    udelay_cnt(60U);
    rmw32(afe + 0x00U, 1U, 0U);
    rmw32(afe + 0x08U, 0U, 1U << 21);
    udelay_cnt(30U);
    rmw32(afe + 0x08U, 0U, 1U << 20);
    udelay_cnt(60U);
    rmw32(afe + 0x00U, 0U, 0x003e0000U);
    udelay_cnt(800U);
    rmw32(afe + 0x00U, 0x003e0000U, 0U);
    rmw32(afe + 0x08U, (1U << 21) | (1U << 20), 0U);
    (void)rfspi_wr(va, 0x70U, 5U);
    return 0;
}

static int btif_tx_bytes(unsigned long btif, const unsigned char *buf, unsigned len)
{
    for (unsigned i = 0; i < len; ++i) {
        int ready = 0;
        for (unsigned j = 0; j < 500U; ++j) {
            unsigned lsr = rd32(btif + 0x14U);
            if (lsr == ~0U) return -1;
            if (lsr & 0x60U) { ready = 1; break; }
            udelay_cnt(100U);
        }
        if (!ready) return -2;
        wr32(btif + 0x00U, (unsigned)buf[i]);
    }
    return 0;
}
static int btif_rx_evt(unsigned long btif, unsigned char *buf, unsigned cap, unsigned timeout_ms)
{
    unsigned n = 0, want = 3U, waited = 0, max_wait = timeout_ms * 10U;
    while (n < want) {
        unsigned lsr = rd32(btif + 0x14U);
        if (lsr == ~0U) return -1;
        if (!(lsr & 1U)) {
            if (waited++ >= max_wait) return -3;
            udelay_cnt(100U);
            continue;
        }
        unsigned v = rd32(btif + 0x00U) & 0xffU;
        if (n == 0U && v != 0x04U) {
            if (waited++ >= max_wait) return -4;
            continue;
        }
        buf[n++] = (unsigned char)v;
        if (n == 3U) {
            want = 3U + (unsigned)buf[2];
            if (want > cap) return -5;
        }
    }
    return (int)n;
}
static int btif_hci_cmd(unsigned long btif, unsigned opcode, const unsigned char *params,
                        unsigned plen, unsigned char *evt, unsigned *evt_len)
{
    unsigned char cmd[260];
    if (plen > 255U) return -1;
    cmd[0] = 0x01U;
    cmd[1] = (unsigned char)(opcode & 0xffU);
    cmd[2] = (unsigned char)((opcode >> 8) & 0xffU);
    cmd[3] = (unsigned char)plen;
    if (plen) memcpy(cmd + 4, params, plen);
    int rc = btif_tx_bytes(btif, cmd, plen + 4U);
    if (rc) return rc;
    for (unsigned i = 0; i < 6U; ++i) {
        int got = btif_rx_evt(btif, evt, 260U, 1000U);
        if (got < 0) return got;
        if (evt[1] == 0x0eU && got >= 7 &&
            evt[4] == (unsigned char)(opcode & 0xffU) &&
            evt[5] == (unsigned char)((opcode >> 8) & 0xffU)) {
            if (evt_len) *evt_len = (unsigned)got;
            return evt[6] ? -(100 + (int)evt[6]) : 0;
        }
    }
    return -6;
}

static LCK_GRP_DECLARE(g_bt_tx_grp, "chopin-bt-tx");
static LCK_MTX_DECLARE(g_bt_tx_lck, &g_bt_tx_grp);
#define CHOPIN_BT_STREAM_BYTES 65536U
static unsigned char g_bt_tx_stream[CHOPIN_BT_STREAM_BYTES];
static unsigned g_bt_tx_head, g_bt_tx_bytes;
static volatile unsigned g_bt_worker_live;
static uint16_t g_bt_vsc_op[16];
static unsigned char g_bt_vsc_p0[16];
static unsigned g_bt_vsc_n;

int chopin_bt_live_busy(void) { return g_fd.bt_live != 0U; }
int chopin_bt_transport_ready(void) { return g_bt_worker_live && g_fd.bt_live && !g_fd.bt_err; }

int chopin_bt_tx_enqueue(const unsigned char *p, unsigned n)
{
    if (!p || !n || n > CHOPIN_BT_STREAM_BYTES) return -1;
    int err = -1;
    lck_mtx_lock(&g_bt_tx_lck);
    if (g_bt_worker_live && g_fd.bt_live && n <= CHOPIN_BT_STREAM_BYTES - g_bt_tx_bytes) {
        for (unsigned i = 0; i < n; ++i)
            g_bt_tx_stream[(g_bt_tx_head + g_bt_tx_bytes + i) % CHOPIN_BT_STREAM_BYTES] = p[i];
        g_bt_tx_bytes += n; err = 0;
    }
    lck_mtx_unlock(&g_bt_tx_lck);
    return err;
}

static int chopin_bt_take_tx(unsigned char *out, unsigned cap)
{
    int res = 0;
    lck_mtx_lock(&g_bt_tx_lck);
    if (g_bt_tx_bytes) {
        unsigned char h[5] = {0};
        for (unsigned i = 0; i < 5U && i < g_bt_tx_bytes; ++i)
            h[i] = g_bt_tx_stream[(g_bt_tx_head + i) % CHOPIN_BT_STREAM_BYTES];
        unsigned hdr = (h[0] == 1 || h[0] == 3) ? 4U : (h[0] == 2 || h[0] == 5) ? 5U : 0U;
        if (!hdr) res = -1;
        else if (g_bt_tx_bytes >= hdr) {
            unsigned len = hdr + ((h[0] == 1 || h[0] == 3) ? h[3]
                : ((unsigned)h[3] | ((unsigned)h[4] << 8)) & (h[0] == 5 ? 0x3fffU : 0xffffU));
            if (len > cap) res = -1;
            else if (g_bt_tx_bytes >= len) {
                for (unsigned i = 0; i < len; ++i)
                    out[i] = g_bt_tx_stream[(g_bt_tx_head + i) % CHOPIN_BT_STREAM_BYTES];
                g_bt_tx_head = (g_bt_tx_head + len) % CHOPIN_BT_STREAM_BYTES;
                g_bt_tx_bytes -= len; res = (int)len;
            }
        }
    }
    lck_mtx_unlock(&g_bt_tx_lck);
    return res;
}

static void chopin_bt_vsc_note(const unsigned char *p, unsigned n)
{
    if (n < 5U || p[0] != 1U || p[2] < 0xFCU) return;
    uint16_t op = (uint16_t)((unsigned)p[1] | ((unsigned)p[2] << 8));
    for (unsigned i = 0; i < g_bt_vsc_n; ++i) if (g_bt_vsc_op[i] == op) { g_bt_vsc_p0[i] = p[4]; return; }
    if (g_bt_vsc_n < 16U) { g_bt_vsc_op[g_bt_vsc_n] = op; g_bt_vsc_p0[g_bt_vsc_n] = p[4]; ++g_bt_vsc_n; }
}

static int btif_rx_h4(unsigned long btif, unsigned char *buf, unsigned cap)
{
    unsigned lsr = rd32(btif + 0x14U);
    if (lsr == ~0U) return -1;
    if (!(lsr & 1U)) return 0;
    unsigned n = 0, hdr = 0, want = 1U, waited = 0;
    while (n < want) {
        lsr = rd32(btif + 0x14U);
        if (lsr == ~0U) return -1;
        if (!(lsr & 1U)) {
            if (waited++ >= 5000U) return n == 0 ? 0 : -3;
            udelay_cnt(100U); continue;
        }
        waited = 0;
        unsigned v = rd32(btif + 0x00U) & 0xffU;
        if (n == 0U) {
            if (v == 0x04U) hdr = 3U;
            else if (v == 0x03U) hdr = 4U;
            else if (v == 0x02U || v == 0x05U) hdr = 5U;
            else continue;
            want = hdr;
        }
        if (n >= cap) return -5;
        buf[n++] = (unsigned char)v;
        if (n == hdr) {
            unsigned pay = (buf[0] == 0x04U) ? (unsigned)buf[2]
                         : (buf[0] == 0x03U) ? (unsigned)buf[3]
                         : (((unsigned)buf[3] | ((unsigned)buf[4] << 8)) & (buf[0] == 0x05U ? 0x3fffU : 0xffffU));
            want = hdr + pay;
            if (want > cap) return -5;
        }
    }
    return (int)n;
}

static void chopin_bt_worker(void *arg, wait_result_t wr)
{
    (void)arg; (void)wr;
    static unsigned char pkt[4096];
    unsigned long btif = g_fd.btif_va;
    unsigned idle_ticks = 0;
    while (g_fd.bt_live && btif) {
        int busy = 0;
        int n = chopin_bt_take_tx(pkt, sizeof(pkt));
        if (n < 0) { g_fd.bt_err = 1; break; }
        if (n > 0) {
            busy = 1; ++g_fd.bt_tx_cnt;
            unsigned opcode = (pkt[0] == 1U) ? ((unsigned)pkt[1] | ((unsigned)pkt[2] << 8)) : 0U;
            if (n >= 4 && pkt[0] == 1U && opcode == 0x204AU) {
                static const unsigned char rep[8] = {0x04, 0x0E, 0x05, 0x01, 0x4A, 0x20, 0x00, 0x00};
                ++g_fd.bt_rx_cnt;
                chopin_bluetooth_bridge_rx(rep, sizeof(rep));
                continue;
            }
            if (n >= 10 && pkt[0] == 1U && pkt[2] == 0x20U) {
                unsigned at = (opcode == 0x200BU || opcode == 0x2006U) ? 9U
                            : (opcode == 0x200DU && n >= 17 ? 16U : 0U);
                if (at && at < (unsigned)n && pkt[at] != 0U) pkt[at] = 0U;
            }
            /* Never forward Apple/Broadcom vendor-specific commands (OGF 0x3F, 0xFC00..0xFFFF)
             * to MediaTek MT6635 BT firmware: opcode collisions corrupt MT6635 PTA/coex/RF state
             * and break 2.4GHz Wi-Fi TX. Synthesize Command Complete locally. */
            if (n >= 4 && pkt[0] == 1U && pkt[2] >= 0xFCU) {
                unsigned prev_n = g_bt_vsc_n;
                chopin_bt_vsc_note(pkt, (unsigned)n);
                if (g_bt_vsc_n != prev_n)
                    IOLog("BT_HCI: VSC_STUB opc=%04x len=%d p0=%02x\n", opcode, n, n >= 5 ? pkt[4] : 0U);
                unsigned char rep[15];
                memset(rep, 0, sizeof(rep));
                rep[0] = 0x04U; rep[1] = 0x0EU; rep[2] = 12U; rep[3] = 0x01U;
                rep[4] = pkt[1]; rep[5] = pkt[2]; rep[6] = 0x00U;
                if (n >= 5) rep[7] = pkt[4];
                ++g_fd.bt_rx_cnt;
                chopin_bluetooth_bridge_rx(rep, sizeof(rep));
                continue;
            }
            if (btif_tx_bytes(btif, pkt, (unsigned)n) != 0) { g_fd.bt_err = 2; break; }
        }
        n = btif_rx_h4(btif, pkt, sizeof(pkt));
        if (n < 0) { g_fd.bt_err = 3; break; }
        if (n > 0) {
            busy = 1; ++g_fd.bt_rx_cnt;
            if (n >= 7 && pkt[0] == 4U && pkt[1] == 0x0FU) {
                unsigned opc = (unsigned)pkt[5] | ((unsigned)pkt[6] << 8);
                if (opc == 0x0C5BU || pkt[6] >= 0xFCU) {
                    unsigned char st = pkt[3], ncmd = pkt[4], olo = pkt[5], ohi = pkt[6];
                    pkt[1] = 0x0E; pkt[2] = 0x04; pkt[3] = ncmd; pkt[4] = olo; pkt[5] = ohi; pkt[6] = st;
                }
            }
            if (n >= 7 && pkt[0] == 4U && pkt[1] == 0x0EU) {
                unsigned opc = (unsigned)pkt[4] | ((unsigned)pkt[5] << 8);
                if (opc == 0x1002U && n >= 71 && !pkt[6]) {
                    pkt[7 + 18] |= 0x0C;
                    pkt[7 + 36] &= 0x01; pkt[7 + 37] = 0x00; pkt[7 + 38] &= 0x80;
                } else if (opc == 0x2003U && n >= 15 && !pkt[6]) {
                    pkt[7 + 1] &= (unsigned char)~0x30U;
                } else if (pkt[5] == 0x20U && n == 7 && pkt[6] == 0x0CU) {
                    pkt[6] = 0x00;
                } else if (opc == 0x0C5BU && n == 7 && pkt[6] != 0U) {
                    pkt[6] = 0x00;
                } else if (pkt[5] >= 0xFCU && n == 7 && pkt[6] != 0U) {
                    pkt[6] = 0x00;
                    if ((unsigned)n + 8U <= sizeof(pkt)) {
                        memset(pkt + n, 0, 8);
                        for (unsigned i = 0; i < g_bt_vsc_n; ++i)
                            if (g_bt_vsc_op[i] == opc) { pkt[n] = g_bt_vsc_p0[i]; break; }
                        n += 8; pkt[2] = (unsigned char)(pkt[2] + 8U);
                    }
                }
            }
            if (pkt[0] == 4U && n >= 6) {
                unsigned ev = pkt[1];
                if (ev == 0x03U || ev == 0x05U || ev == 0x36U || (ev == 0x0EU && n >= 7 && pkt[6]))
                    IOLog("BT_HCI: ev=%02x st=%02x p=%02x%02x tx=%u rx=%u\n",
                          ev, ev == 0x0EU ? pkt[6] : pkt[3], pkt[4], pkt[5], g_fd.bt_tx_cnt, g_fd.bt_rx_cnt);
            }
            chopin_bluetooth_bridge_rx(pkt, (unsigned)n);
        }
        if (busy) { idle_ticks = 0; } else { if (idle_ticks < 25U) ++idle_ticks; delay_for_interval(idle_ticks >= 25U ? 20U : 2U, NSEC_PER_MSEC); }
    }
    IOLog("BT_HCI: WORKER_EXIT err=%u tx=%u rx=%u\n", g_fd.bt_err, g_fd.bt_tx_cnt, g_fd.bt_rx_cnt);
    g_bt_worker_live = 0;
    thread_terminate(current_thread());
}

__attribute__((noinline)) static void chopin_bt_stage1_bringup(
    const unsigned long *va, volatile unsigned char *emi0_va, unsigned long long emi_sz,
    const volatile unsigned char *fw_va, unsigned long long fw_sz)
{
#define BT_STAT(fmt, ...) do { snprintf(g_fd.bt_stat, sizeof(g_fd.bt_stat), fmt, ##__VA_ARGS__); IOLog("CHOPIN_BT: %s\n", g_fd.bt_stat); } while (0)
    const volatile unsigned char *pack = NULL;
    unsigned pack_sz = 0;
    if (find_bundle_item(fw_va, fw_sz, 6U, &pack, &pack_sz) != 0 || pack_sz < 64U) {
        BT_STAT("stage=0 err=no_slot6 pack_sz=%u", pack_sz);
        return;
    }
    unsigned magic = le32_at(pack), mcu_sz = le32_at(pack + 4U), bt_sz = le32_at(pack + 8U);
    if (magic != 0x31544243U || mcu_sz <= 0x30U || bt_sz <= 0x30U || 16U + mcu_sz + bt_sz > pack_sz) {
        BT_STAT("stage=0 err=bad_subhdr magic=%08x", magic);
        return;
    }
    const volatile unsigned char *mcu_img = pack + 16U, *bt_img = pack + 16U + mcu_sz;
    unsigned mcu_eoff = ((unsigned)mcu_img[26] << 16) | ((unsigned)mcu_img[25] << 8);
    unsigned bt_eoff  = ((unsigned)bt_img[26]  << 16) | ((unsigned)bt_img[25]  << 8);
    unsigned mcu_body = mcu_sz - 0x30U, bt_body = bt_sz - 0x30U;
    if ((unsigned long long)mcu_eoff + mcu_body > emi_sz ||
        (unsigned long long)bt_eoff + bt_body > emi_sz) {
        BT_STAT("stage=1 err=emi_oob");
        return;
    }
    io_copy(emi0_va + mcu_eoff, mcu_img + 0x30U, mcu_body);
    io_copy(emi0_va + bt_eoff,  bt_img  + 0x30U, bt_body);
    __asm__ volatile("dsb sy" ::: "memory");
    BT_STAT("stage=1 fw_loaded mcu=%x+%x bt=%x+%x", mcu_eoff, mcu_body, bt_eoff, bt_body);

    unsigned long bgf_top = ml_io_map_unmappable(0x18800000U, 0x1000U, 0x7U);
    unsigned long bgf_sub = ml_io_map_unmappable(0x18812000U, 0x1000U, 0x7U);
    unsigned long btif    = ml_io_map_unmappable(0x1100c000U, 0x1000U, 0x7U);
    if (!bgf_top || !bgf_sub || !btif) { BT_STAT("stage=2 err=iomap"); return; }

    wr32(va[8] + 0x0128U, 0x00020002U);
    rmw32(va[5] + 0x0014U, 1U, 0U);
    rmw32(va[5] + 0x3008U, 0U, (1U << 21) | (1U << 20));
    udelay_cnt(50U);

    unsigned last = 0;
    rmw32(va[5] + 0x1874U, 0U, 1U);
    if (poll_reg(va[5] + 0x0114U, 0x03000000U, 0x03000000U, 1, 50000U, &last) != 0) {
        unsigned r08 = rd32(va[5] + 0x0008U);
        BT_STAT("stage=2a retry_rgu08 r114=%08x r08=%08x r874=%08x", last, r08, rd32(va[5] + 0x1874U));
        wr32(va[5] + 0x0008U, 0x42540080U | (r08 & 0x0000ff7fU));
        if (poll_reg(va[5] + 0x0114U, 0x03000000U, 0x03000000U, 1, 50000U, &last) != 0) {
            rmw32(va[5] + 0x3008U, (1U << 20) | (1U << 21), 0U); BT_STAT("stage=2a err=pwr114 last=%08x r124=%08x", last, rd32(va[5] + 0x0124U));
            return;
        }
    }
    if (poll_reg(va[5] + 0x0124U, 0x01000000U, 0x01000000U, 1, 50000U, &last) != 0 ||
        poll_reg(va[5] + 0x0124U, 0x00000003U, 0x00000003U, 1, 50000U, &last) != 0) {
        rmw32(va[5] + 0x3008U, (1U << 20) | (1U << 21), 0U); BT_STAT("stage=2b err=pwr124 last=%08x", last);
        return;
    }
    static const struct { unsigned short off; unsigned char clr, wait; } slp3[4] = {
        {0x1610U, 0x10U, 0x80U}, {0x1610U, 0x01U, 0x08U},
        {0x1614U, 0x10U, 0x80U}, {0x1614U, 0x01U, 0x08U},
    };
    for (unsigned si = 0; si < 4U; ++si) {
        rmw32(va[5] + slp3[si].off, slp3[si].clr, 0U);
        if (poll_reg(va[5] + slp3[si].off, slp3[si].wait, 0U, 1, 50000U, &last) != 0) {
            rmw32(va[5] + 0x3008U, (1U << 20) | (1U << 21), 0U);
            BT_STAT("stage=3%c err=%08x", 'a' + (int)si, last);
            return;
        }
    }

    udelay_cnt(450U);
    if (poll_reg(bgf_sub + 0x0000U, ~0U, 0x8a00U, 1, 50000U, &last) != 0) {
        rmw32(va[5] + 0x3008U, (1U << 20) | (1U << 21), 0U); BT_STAT("stage=4 err=bgf_ipid last=%08x", last);
        return;
    }
    BT_STAT("stage=4 bgf_up ipid=%08x hw=%08x fw=%08x ipv=%08x",
          last, rd32(bgf_sub + 0x0004U), rd32(bgf_sub + 0x0008U), rd32(bgf_sub + 0x0010U));

    rmw32(bgf_top + 0x0100U, 1U << 31, 0U);
    wr32(bgf_top + 0x0104U, 4U);
    rmw32(va[5] + 0x001cU, 1U, 0U);
    rmw32(va[5] + 0x0014U, 0U, 1U);
    wr32(va[8] + 0x0128U, 0x00020002U);
    rmw32(va[8] + 0x01a8U, 1U, 0U);
    if (poll_reg(bgf_top + 0x016cU, ~0U, 0x1d1eU, 1, 500000U, &last) != 0) {
        rmw32(va[5] + 0x3008U, 1U << 20, 0U);
        rmw32(va[5] + 0x3008U, 1U << 21, 0U);
        BT_STAT("stage=5 err=mcu_idle last=%08x cr22c=%08x", last, rd32(va[8] + 0x022cU));
        return;
    }
    /* Match stock conninfra consys_bus_clock_ctrl(OFF): release AFE/WBG force bits [21:20]
     * so 2.4GHz Wi-Fi TX is not gated after BGF MCU comes up. */
    rmw32(va[5] + 0x3008U, 1U << 20, 0U);
    rmw32(va[5] + 0x3008U, 1U << 21, 0U);
    BT_STAT("stage=5 mcu_idle=%08x afe08=%08x", last, rd32(va[5] + 0x3008U));

    wr32(va[0] + 0x0084U, 1U << 31);
    udelay_cnt(50U);
    unsigned cg0 = rd32(va[0] + 0x0090U);
    wr32(btif + 0x0cU, 0U);
    wr32(btif + 0x6cU, 1U);
    rmw32(btif + 0x48U, 1U, 0U);
    wr32(btif + 0x08U, 2U); wr32(btif + 0x08U, 0U);
    wr32(btif + 0x08U, 4U); wr32(btif + 0x08U, 0U);
    wr32(btif + 0x60U, 0x18U);
    wr32(btif + 0x4cU, 4U);
    wr32(btif + 0x04U, 0U);
    wr32(va[8] + 0x0030U, 2U);
    (void)poll_reg(va[8] + 0x0030U, 4U, 0U, 1, 20000U, NULL);
    wr32(va[8] + 0x0034U, 1U);
    wr32(btif + 0x64U, 0U); udelay_cnt(160U);
    wr32(btif + 0x64U, 1U); udelay_cnt(500U);
    for (unsigned i = 0; i < 64U; ++i) {
        if (!(rd32(btif + 0x14U) & 1U)) break;
        (void)rd32(btif + 0x00U);
    }
    BT_STAT("stage=6 btif_init cg0=%08x lsr=%08x dma=%08x",
          cg0, rd32(btif + 0x14U), rd32(btif + 0x4cU));

    static const unsigned char wmt_on[10] = {1, 0x6f, 0xfc, 6, 1, 6, 2, 0, 0, 1};
    static const unsigned char wmt_ack[8] = {4, 0xe4, 5, 2, 6, 1, 0, 0};
    unsigned char evt[260];
    if (btif_tx_bytes(btif, wmt_on, sizeof(wmt_on)) != 0) {
        BT_STAT("stage=7 err=wmt_tx");
        return;
    }
    int got = btif_rx_evt(btif, evt, sizeof(evt), 3000U);
    if (got != (int)sizeof(wmt_ack) || memcmp(evt, wmt_ack, sizeof(wmt_ack)) != 0) {
        BT_STAT("stage=7 err=wmt_rx got=%d e=%02x %02x %02x %02x",
              got, got > 0 ? evt[0] : 0, got > 1 ? evt[1] : 0, got > 2 ? evt[2] : 0, got > 3 ? evt[3] : 0);
        return;
    }
    BT_STAT("stage=7 wmt_func_on_ok");
    {
        static const unsigned char wmt_cal[9] = {1, 0x6f, 0xfc, 5, 1, 0x14, 1, 0, 3};
        if (btif_tx_bytes(btif, wmt_cal, sizeof(wmt_cal)) == 0) {
            int cgot = btif_rx_evt(btif, evt, sizeof(evt), 5000U);
            BT_STAT("stage=7b cal_got=%d e=%02x %02x %02x %02x %02x %02x %02x %02x",
                  cgot,
                  cgot > 0 ? evt[0] : 0, cgot > 1 ? evt[1] : 0,
                  cgot > 2 ? evt[2] : 0, cgot > 3 ? evt[3] : 0,
                  cgot > 4 ? evt[4] : 0, cgot > 5 ? evt[5] : 0,
                  cgot > 6 ? evt[6] : 0, cgot > 7 ? evt[7] : 0);
        } else {
            BT_STAT("stage=7b cal_tx_err");
        }
    }

    unsigned elen = 0;
    int rc = btif_hci_cmd(btif, 0x0c03U, NULL, 0U, evt, &elen);
    if (rc != 0) { BT_STAT("stage=8 err=hci_reset rc=%d", rc); return; }
    rc = btif_hci_cmd(btif, 0x1001U, NULL, 0U, evt, &elen);
    if (rc != 0 || elen < 15U) { BT_STAT("stage=8 err=hci_ver rc=%d len=%u", rc, elen); return; }
    unsigned hci_ver = evt[7], mfg = (unsigned)evt[11] | ((unsigned)evt[12] << 8);
    unsigned subver = (unsigned)evt[13] | ((unsigned)evt[14] << 8);
    rc = btif_hci_cmd(btif, 0x1009U, NULL, 0U, evt, &elen);
    if (rc != 0 || elen < 13U) {
        BT_STAT("stage=8 ver_ok(hci=%u mfg=%04x sub=%04x) err=bdaddr rc=%d len=%u",
              hci_ver, mfg, subver, rc, elen);
        return;
    }
    BT_STAT("stage=9 READY hci_ver=%u mfg=%04x subver=%04x bdaddr=%02x:%02x:%02x:%02x:%02x:%02x",
          hci_ver, mfg, subver, evt[12], evt[11], evt[10], evt[9], evt[8], evt[7]);
    g_fd.btif_va = btif; g_fd.bt_live = 1U; g_bt_worker_live = 1U;
    thread_t bt_thr;
    if (kernel_thread_start(chopin_bt_worker, NULL, &bt_thr) == KERN_SUCCESS) {
        thread_deallocate(bt_thr);
        int brc = chopin_bluetooth_bridge_start();
        if (brc != 0) BT_STAT("stage=9 READY bridge_err=%d", brc);
    } else {
        g_bt_worker_live = 0U;
        BT_STAT("stage=9 READY worker_thr_err");
    }
#undef BT_STAT
}


int yukino_wifi_board_probe(struct lk_wifi_probe *out, const struct lk_wifi_bundle *bundle)
{
    (void)bundle;
    struct chopin_wifi_state *fd = &g_fd;
    memset(fd, 0, sizeof(*fd));
    fd->err = -99;
    fd->net_rc = -99;

    DTEntry node;
    const void *dtv = NULL;
    unsigned dtl = 0;
    unsigned long long emi[4] = {0, 0, 0, 0}, fw_pa = 0, fw_sz = 0;
    if (SecureDTLookupEntry(NULL, "/yukino-connsys", &node) == kSuccess) {
        if (SecureDTGetProperty(node, "emi-reg", &dtv, &dtl) == kSuccess && dtl == 32U) {
            const unsigned char *p = (const unsigned char *)dtv;
            for (unsigned k = 0; k < 4U; ++k)
                emi[k] = le64_at(p + k * 8U);
        }
        if (SecureDTGetProperty(node, "firmware", &dtv, &dtl) == kSuccess && dtl == 16U) {
            const unsigned char *fp = (const unsigned char *)dtv;
            fw_pa = le64_at(fp);
            fw_sz = le64_at(fp + 8U);
        }
    }

    unsigned stage = 2, mon_mask = 0, vid = 0, aid = 0, wf_mcu = 0;
    int err = 0;
    const volatile unsigned char *fw_va = NULL;
    volatile unsigned char *emi0_va = NULL;
    volatile unsigned char *dma_va = NULL;

    static const struct { unsigned pa, sz; } pas[14] = {
        {0x10001000U, 0x1000U}, {0x10005000U, 0x1000U}, {0x10006000U, 0x1000U},
        {0x1020e000U, 0x1000U}, {0x11ea0000U, 0x1000U}, {0x18000000U, 0x10000U},
        {0x18024000U, 0x4000U}, {0x18050000U, 0x4000U}, {0x18060000U, 0x1000U},
        {0x18070000U, 0x4000U}, {0x184b0000U, 0x1000U}, {0x184c0000U, 0x4000U},
        {0x18500000U, 0x10000U}, {0x18402000U, 0x1000U},
    };
    unsigned long *va = fd->va;
    for (unsigned i = 0; i < 14U; ++i) {
        va[i] = ml_io_map(pas[i].pa, pas[i].sz);
        if (!va[i]) { stage = 1; err = -10; goto fail; }
    }

    static const struct { unsigned short ana, con, mon; unsigned char sel, bit; } vcn[4] = {
        {0x0000U, 0x1c2eU, 0x1c32U, 0U,   0U},
        {0x202eU, 0x1c1cU, 0x1c20U, 4U,   0U},
        {0x1f98U, 0x1bf4U, 0x1be6U, 0xdU, 15U},
        {0x1f9cU, 0x1c1aU, 0x1c0cU, 0xdU, 15U},
    };
    for (unsigned i = 0; i < 4U; ++i) {
        unsigned short w = 0;
        if (vcn[i].ana) {
            if (yukino_pwrap_read16(vcn[i].ana, &w) != 0) { err = -11 - (int)i; goto fail; }
            unsigned short want = (unsigned short)((w & ~0x0f00U) | ((unsigned)vcn[i].sel << 8));
            if (want != w) {
                (void)yukino_pwrap_write16(vcn[i].ana, want);
                (void)yukino_pwrap_read16(vcn[i].ana, &w);
                if ((w & 0x0f00U) != ((unsigned)vcn[i].sel << 8)) {
                    (void)yukino_pwrap_write16(0x03a8U, 0x9ca6U);
                    (void)yukino_pwrap_write16(vcn[i].ana, want);
                    (void)yukino_pwrap_write16(0x03a8U, 0U);
                    (void)yukino_pwrap_read16(vcn[i].ana, &w);
                }
            }
            if (((w >> 8) & 0xfU) != vcn[i].sel) { err = -11 - (int)i; goto fail; }
        }
        if (yukino_pwrap_read16(vcn[i].con, &w) != 0 ||
            yukino_pwrap_write16(vcn[i].con, (unsigned short)(w | (1U << vcn[i].bit))) != 0) {
            err = -11 - (int)i;
            goto fail;
        }
    }
    udelay_cnt(500U);
    for (unsigned i = 0; i < 4U; ++i) {
        unsigned short m = 0;
        if (yukino_pwrap_read16(vcn[i].mon, &m) == 0 && (m & 1U))
            mon_mask |= (1U << i);
    }
    if (mon_mask != 0xfU) { err = -15; goto fail; }

    {
        unsigned short dw = 0, dw2 = 0, vw = 0, vm = 0;
        (void)yukino_pwrap_read16(0x0788U, &dw);
        (void)yukino_pwrap_write16(0x078cU, 0x0018U);
        (void)yukino_pwrap_write16(0x078aU, 0x0020U);
        (void)yukino_pwrap_read16(0x1be2U, &vw);
        (void)yukino_pwrap_write16(0x1be2U, (unsigned short)(vw & ~2U));
        (void)yukino_pwrap_read16(0x1c08U, &vw);
        (void)yukino_pwrap_write16(0x1c08U, (unsigned short)(vw & ~2U));
        (void)yukino_pwrap_read16(0x1b88U, &vw);
        (void)yukino_pwrap_write16(0x1b88U, (unsigned short)(vw | 1U));
        udelay_cnt(200U);
        (void)yukino_pwrap_read16(0x0788U, &dw2);
        (void)yukino_pwrap_read16(0x1b8cU, &vm);
        unsigned g84 = rd32(va[1] + 0x3a0U);
        rmw32(va[1] + 0x3a0U, 0x70000U, 0x20000U);
        fd->rf_dbg = ((unsigned)(dw & 0x3fU) << 16) | ((unsigned)(dw2 & 0x3fU) << 8) | ((unsigned)(vm & 1U) << 4) | ((g84 >> 16) & 7U);
    }

    static struct conn_op seq_pwr[] = {
        {2, 0, 0x000U, ~1U, (0x0b16U << 16) | 1U},
        {3, 0, 0x504U, ~0U, 1U},
        {2, 0, 0x304U, ~0U, 1U << 2},
        {2, 0, 0x304U, ~0U, 1U << 3},
        {2, 2, 0x16cU, 1U << 1, 1U << 1},
        {2, 2, 0x170U, 1U << 1, 1U << 1},
        {2, 0, 0x304U, ~(1U << 4), 0U},
        {2, 0, 0x304U, ~(1U << 1), 0U},
        {2, 0, 0x304U, ~0U, 1U << 0},
        {0, 1, 0x718U, 0U, 1U << 2},
        {0, 2, 0x724U, 1U << 2, 0U},
        {0, 1, 0x2a4U, 0U, 1U << 14},
        {0, 2, 0x228U, 1U << 14, 0U},
        {0, 1, 0x2a4U, 0U, 1U << 13},
        {0, 2, 0x228U, 1U << 13, 0U},
        {0, 3, 0U,     0U, 6000U},
        {1, 1, 0x458U, 0U, 0xffff0000U},
        {1, 1, 0x454U, 0U, 0x11110000U},
        {1, 1, 0x468U, 0U, 0x0fffffffU},
        {1, 1, 0x464U, 0U, 0x01111111U},
        {1, 1, 0x438U, 0U, 0x0000f000U},
        {1, 1, 0x434U, 0U, 0x00004000U},
        {4, 0, 0x000U, 0xfffc0007U, 0x00008248U},
        {4, 0, 0x058U, ~0U, 0x4800U},
        {4, 0, 0x074U, ~0U, 0x4800U},
        {8, 1, 0x1a0U, 0U, 1U},
        {8, 2, 0x184U, 1U << 5, 0U},
    };
    stage = 3;
    err = run_ops(va, seq_pwr, (unsigned)(sizeof(seq_pwr) / sizeof(seq_pwr[0])), 99U, NULL, -20);
    if (err) goto fail;

    stage = 4;
    (void)poll_reg(va[5] + 0x1000U, ~0U, 0x20010101U, 1, 300000U, &vid);
    if (vid != 0x20010101U) { err = -50; goto fail; }
    stage = 5;

    err = soc3_adie_afe_init(va, &aid);
    if (err) goto fail;
    stage = 6;

    if (fw_pa && fw_sz >= 128ULL)
        fw_va = (const volatile unsigned char *)ml_io_map_unmappable((unsigned long)fw_pa, (unsigned long)fw_sz, 0x7U);
    if (emi[0] && emi[1] >= 0x300000ULL)
        emi0_va = (volatile unsigned char *)ml_io_map_unmappable((unsigned long)emi[0], (unsigned long)emi[1], 0x7U);
    if (emi[2] && emi[3] >= (unsigned long long)SOC3_DMA_MAP_SZ)
        dma_va = (volatile unsigned char *)ml_io_map_unmappable((unsigned long)emi[2], SOC3_DMA_MAP_SZ, 0x7U);

    for (unsigned k = 0; k < 2U; ++k) {
        if (emi[k * 2U])
            rmw32(va[8] + 0x1c4U + k * 8U, 0x000fffffU, (unsigned)(emi[k * 2U] >> 16));
    }

    static struct conn_op seq_wf[] = {
        {8, 0, 0x01d4U, 0xfff00000U, 0x1000U},
        {8, 0, 0x01d8U, 0xfff00000U, 0x1000U},
        {8, 0, 0x01dcU, 0xfff00000U, 0x1000U},
        {5, 0, 0x30f4U, 0x80008000U, 0x03140521U},
        {5, 0, 0x3004U, ~0x80U,      0x0000004fU},
        {5, 1, 0xf000U, 0U,          0x32c8001cU},
        {5, 0, 0x1b00U, ~7U,         0U},
        {5, 0, 0x0008U, ~0x80U,      0x42540000U},
        {5, 1, 0x0090U, 0U,          6U},
        {8, 0, 0x01a4U, ~0U,         1U},
        {8, 2, 0x0184U, 1U << 5,     0U},
        {5, 0, 0x0010U, ~1U,         0U},
        {9, 2, 0x2050U, 1U,          1U},
        {5, 0, 0x3008U, ~0U,         1U << 21},
        {5, 3, 0U,      0U,          30U},
        {5, 0, 0x3008U, ~0U,         1U << 20},
        {5, 3, 0U,      0U,          50U},
        {9, 1, 0x2250U, 0U,          1U},
        {5, 0, 0x0000U, 0xffffU,     0x57460080U},
        {8, 2, 0x02ccU, 1U << 2,     1U << 2},
        {5, 0, 0x1620U, ~1U,         0U},
        {5, 2, 0x1620U, 1U << 3,     0U},
        {5, 0, 0x1624U, ~1U,         0U},
        {5, 2, 0x1624U, 1U << 3,     0U},
        {5, 0, 0xe06cU, ~0U,         1U},
        {10, 2, 0x0010U, ~0U,        0x20010000U},
    };
    err = run_ops(va, seq_wf, (unsigned)(sizeof(seq_wf) / sizeof(seq_wf[0])), 99U, NULL, -130);
    if (err) {
        if (err < -142 && err > -148)
            wr32(va[9] + 0x2250U, 1U);
        goto fail;
    }
    stage = 7;
    if (fw_va && emi0_va)
        chopin_bt_stage1_bringup(va, emi0_va, emi[1], fw_va, fw_sz);

    if (fw_va && emi0_va) {
        static const unsigned hdr_off[2] = {0x27f0e0U, 0x27f0f0U};
        for (unsigned k = 0; k < 2U; ++k) {
            const volatile unsigned char *img = NULL;
            unsigned img_sz = 0;
            if (find_bundle_item(fw_va, fw_sz, 3U + k, &img, &img_sz) == 0 && img_sz > 0x30U) {
                unsigned eoff = le32_at(img + 0x18U) & 0x00ffffffU;
                unsigned body = img_sz - 0x30U;
                if ((unsigned long long)eoff + body <= emi[1]) {
                    io_copy(emi0_va + eoff, img + 0x30U, body);
                    io_copy(emi0_va + hdr_off[k], img, 16U);
                }
            }
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }

    static struct conn_op seq_mcu[] = {
        {5, 1, 0x1120U, 0U,  0x89040000U},
        {12, 1, 0x01dcU, 0U, 0U},
        {12, 1, 0x01e0U, 0U, 0U},
        {5, 0, 0x0018U, ~1U, 0U},
        {5, 0, 0x0010U, ~1U, 1U},
    };
    err = run_ops(va, seq_mcu, (unsigned)(sizeof(seq_mcu) / sizeof(seq_mcu[0])), 99U, NULL, -160);
    if (!err) {
        if (poll_reg(va[11] + 0x1604U, ~0U, 0x00001d1eU, 1, 200000U, &wf_mcu))
            err = -165;
        if (!err) {
            stage = 8;
            if (fw_va && emi0_va && dma_va) {
                if (soc3_wfdma_fwdl(va, emi0_va, emi[1], dma_va, (unsigned)emi[2], fw_va, fw_sz) == 0) {
                    stage = 9;
                    fd->ready = 1U;
                    fd->enabled = 1U;
                }
            }
        }
    }

fail:
    fd->stage = stage;
    fd->probe_err = err;
    fd->aid = aid;
    fd->wf_mcu = wf_mcu;
    __atomic_store_n(&fd->probed, 1, __ATOMIC_RELEASE);

    if (out) {
        out->stage = stage;
        out->error = err ? err : fd->err;
        out->sync = fd->sy;
        if (fd->ready) {
            out->runtime_ready = 1U;
            out->control_ready = 1U;
            out->device_active = 1U;
            out->nvram_stage = 5U;
            out->nvram_error = 0;
            memcpy(out->nvram.mac, fd->rt_mac, 6U);
            out->nvram.country[0] = 'U';
            out->nvram.country[1] = 'S';
            out->capability.mac_valid = 1U;
            memcpy(out->capability.mac, fd->rt_mac, 6U);
            out->capability.band5 = 1U;
            out->capability.nss = 2U;
        }
    }
    return fd->ready ? 0 : (err ? err : (fd->err ? fd->err : -1));
}

int yukino_wifi_runtime_enable(struct lk_wifi_probe *s, unsigned enabled)
{
    struct chopin_wifi_state *fd = &g_fd;
    if (!fd->ready)
        return -1;
    fd->enabled = enabled ? 1U : 0U;
    if (s)
        s->device_active = fd->enabled;
    if (!fd->enabled) {
        if (fd->scan_active) {
            unsigned char c1b[4] = { fd->scan_seq, 0U, 0U, 0U };
            (void)rt_cmd(0x1bU, 1U, c1b, 4U, 0U, NULL, 0U);
            unsigned ios = fd->scan_ios;
            fd->scan_active = 0U;
            fd->scan_ios = 0U;
            if (ios)
                yukino_wifi_network_scan_complete(0, 0U, fd->scan_received);
        }
        if (fd->sta.phase != LK_WIFI_STA_DOWN)
            yukino_wifi_runtime_disconnect();
    }
    return 0;
}

int yukino_wifi_runtime_scan(struct lk_wifi_probe *s)
{
    (void)s;
    struct chopin_wifi_state *fd = &g_fd;
    if (!fd->ready || !fd->enabled)
        return -1;
    if (fd->scan_active)
        return 0;
    return start_scan_v2(fd, 1U);
}

static unsigned be16_at(const unsigned char *p) { return ((unsigned)p[0] << 8) | p[1]; }
static void put_be16(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }

static unsigned char *rt_zero(unsigned n) { memset(g_rt_buf, 0, n); return g_rt_buf; }

__attribute__((noinline)) static int soc3_tx_mgmt(struct chopin_wifi_state *fd,
                                                  const unsigned char *frame, unsigned len)
{
    if (!fd->ready || !frame || len < 24U || len > 1600U)
        return -22;
    unsigned long wf = fd->wf;
    if (poll_reg(wf + 0x141cU, 0xfffU, fd->txi, 1, 20000U, NULL))
        return -10;
    unsigned ti = fd->txi & 15U;
    unsigned n = (32U + len + 3U) & ~3U;
    volatile unsigned char *tbuf = fd->dma + 0x4000U + ti * 0x1000U;
    volatile unsigned *td = (volatile unsigned *)(void *)(fd->dma + ti * 16U);
    volatile unsigned *t32 = (volatile unsigned *)(void *)tbuf;
    unsigned ftype = (frame[0] >> 2) & 3U, fsub = (frame[0] >> 4) & 0xfU;
    unsigned pid = 32U + ((le16_at(frame + 22U) >> 4) % 96U);
    unsigned band = (fd->sta_ch <= 14U) ? 1U : 2U;

    io_zero(tbuf, 32U);
    unsigned q_idx = (ftype == 0U && (fsub == 0x0U || fsub == 0x2U || fsub == 0xbU)) ? 0x10U : 0U;
    t32[0] = (32U + len) | (16U << 16) | (2U << 23) | (q_idx << 25);
    t32[1] = 5U | (1U << 10) | (12U << 11) | (2U << 16) | (1U << 31);
    unsigned use_fr = 1U;
    unsigned rate_code = (band == 2U) ? 0x4bU : 0x00U;
    unsigned spe_idx = (band == 2U) ? 0U : 24U;
    t32[2] = fsub | (ftype << 4) | (32U << 16) | (use_fr ? (1U << 31) : 0U);
    t32[3] = (7U << 11) | (1U << 28);
    t32[5] = pid | (1U << 9);
    t32[6] = use_fr ? (rate_code << 16) : 0U;
    t32[7] = (fsub << 16) | (ftype << 20) | (use_fr ? ((spe_idx & 0x1fU) << 11) : 0U);
    io_copy(tbuf + 32U, frame, len);

    td[0] = fd->dma_pa + 0x4000U + ti * 0x1000U;
    td[1] = 0x40000000U | ((n & 0x3fffU) << 16);
    td[2] = td[3] = 0U;
    __asm__ volatile("dsb sy" ::: "memory");
    fd->txi = (ti + 1U) & 15U;
    wr32(wf + 0x1418U, fd->txi);
    return poll_reg(wf + 0x141cU, 0xfffU, fd->txi, 1, 100000U, NULL) ? -10 : 0;
}

__attribute__((noinline)) static int soc3_tx_eth(struct chopin_wifi_state *fd,
                                                 const unsigned char *eth, unsigned len,
                                                 unsigned protect)
{
    if (!fd->ready || !eth || len < 14U || len > 1514U)
        return -22;
    if (fd->bss_absent_flag)
        return -35;
    unsigned long wf = fd->wf;
    unsigned ti = fd->dtxi & SOC3_TX0_MASK;
    unsigned next = (ti + 1U) & SOC3_TX0_MASK;
    if (rd32(wf + 0x130cU) == next) {
        soc3_drain_txfd(fd);
        if (poll_reg(wf + 0x130cU, 0xfffU, next, 0, 4000U, NULL)) {
            if (!fd->tx_full_ms) fd->tx_full_ms = mono_ms();
            return -10;
        }
    }
    fd->tx_full_ms = 0U;
    if (fd->tx_busy[ti >> 6] & (1ULL << (ti & 63U))) {
        for (unsigned w = 0U; w < 20U; ++w) {
            soc3_drain_txfd(fd);
            if (!(fd->tx_busy[ti >> 6] & (1ULL << (ti & 63U)))) break;
            udelay_cnt(100U);
        }
        if (fd->tx_busy[ti >> 6] & (1ULL << (ti & 63U))) {
            unsigned short age = (unsigned short)((unsigned short)mono_ms() - fd->tx_ts_ms[ti]);
            if (age < 1500U)
                return -35;
            fd->tx_busy_stall++;
            fd->tx_busy[ti >> 6] &= ~(1ULL << (ti & 63U));
        }
    }
    volatile unsigned char *tbuf = fd->dma + SOC3_TX0_BUF_OFF + ti * 0x800U;
    volatile unsigned *td = (volatile unsigned *)(void *)(fd->dma + 0x24000U + ti * 16U);
    unsigned txd_pa = fd->dma_pa + SOC3_TX0_BUF_OFF + ti * 0x800U;
    volatile unsigned *t32 = (volatile unsigned *)(void *)tbuf;
    for (unsigned i = 0U; i < 16U; i++)
        t32[i] = 0U;

    t32[0] = (32U + len) | (10U << 16);
    t32[1] = 5U | (1U << 10) | (1U << 15) | (1U << 31);
    t32[2] = 32U << 16;
    t32[3] = (7U << 11) | (protect ? 2U : 0U);
    t32[8] = 0x8000U | (ti + 1U);
    t32[10] = txd_pa + 64U;
    t32[11] = 0x8000U | (len & 0x0fffU);
    io_copy(tbuf + 64U, eth, len);

    td[0] = txd_pa;
    td[1] = 0x40400000U;
    td[2] = td[3] = 0U;
    __asm__ volatile("dsb sy" ::: "memory");
    fd->tx_busy[ti >> 6] |= (1ULL << (ti & 63U));
    fd->tx_ts_ms[ti] = (unsigned short)mono_ms();
    fd->dtxi = next;
    wr32(wf + 0x1308U, next);
    return 0;
}

static int soc3_ch_priv(struct chopin_wifi_state *fd, unsigned req, unsigned ch)
{
    unsigned char *b = rt_zero(24U);
    if (req && !++fd->ch_tok) fd->ch_tok = 1U;
    b[1] = fd->ch_tok; b[2] = req ? 0U : 1U; b[3] = (unsigned char)ch;
    b[5] = ch <= 14U ? 1U : 2U;
    b[10] = 0xffU;
    if (req) put32(b + 12U, 4000U);
    return rt_cmd(0x1cU, 1U, b, 24U, 0U, NULL, 0U);
}

__attribute__((noinline, minsize)) static void soc3_parse_peer_ies(struct chopin_wifi_state *fd, const volatile unsigned char *ies, unsigned len)
{
    unsigned at = 0U;
    while (at + 2U <= len) {
        unsigned id = ies[at], elen = ies[at + 1U];
        if (elen > len - at - 2U) break;
        const volatile unsigned char *v = ies + at + 2U;
        if (id == 45U && elen >= 26U) {
            fd->peer.ht = 1U;
            fd->peer.ht_cap = (unsigned short)le16_at(v);
            fd->peer.ampdu = v[2];
            fd->peer.ht_mcs0 = v[3];
            fd->peer.ht_mcs1 = v[4];
        } else if (id == 61U && elen >= 22U) {
            fd->peer.ht_op1 = v[1];
        } else if (id == 191U && elen >= 12U) {
            fd->peer.vht = 1U;
            fd->peer.vht_cap = le32_at(v);
            fd->peer.vht_rx_mcs = (unsigned short)le16_at(v + 4U);
            fd->peer.vht_tx_mcs = (unsigned short)le16_at(v + 8U);
        } else if (id == 192U && elen >= 5U) {
            fd->peer.vht_bw = v[0];
            fd->peer.vht_s1 = v[1];
        } else if (id == 221U && elen >= 7U && v[0] == 0x00U && v[1] == 0x50U && v[2] == 0xf2U && v[3] == 0x02U) {
            fd->peer.wmm = 1U;
        } else if (id == 255U && elen >= 22U && v[0] == 35U) {
            fd->peer.he = 1U;
            io_copy(fd->peer.he_mac, v + 1U, 6U);
            io_copy(fd->peer.he_phy, v + 7U, 11U);
            fd->peer.he_rx_mcs = (unsigned short)(le16_at(v + 18U) | 0xfff0U);
            fd->peer.he_tx_mcs = (unsigned short)le16_at(v + 20U);
        } else if (id == 255U && elen >= 7U && v[0] == 36U) {
            fd->peer.he_op_ok = 1U;
            io_copy(fd->peer.he_op, v + 1U, 6U);
        }
        at += 2U + elen;
    }
}

__attribute__((noinline, minsize)) static int soc3_set_bss_info(struct chopin_wifi_state *fd, unsigned conn, unsigned port_open, unsigned idle)
{
    unsigned char *b = rt_zero(116U);
    unsigned ch = fd->sta_ch ? fd->sta_ch : 1U;
    unsigned band = ch <= 14U ? 1U : 2U;
    unsigned op = band == 2U ? 0x0ff0U : 0x0fffU;
    unsigned basic = band == 2U ? 0x0150U : 0x000fU;
    unsigned use_ht = (!idle && conn && fd->peer.ht) ? 1U : 0U;
    unsigned use_vht = (use_ht && band == 2U && fd->peer.vht) ? 1U : 0U;
    unsigned use_he = (use_ht && fd->peer.he) ? 1U : 0U;
    unsigned phy = band == 2U ? 0x18U : 0x13U;
    if (use_vht) phy |= 0x20U;
    if (use_he) phy |= 0x40U;
    b[1] = conn ? 0U : 1U;
    if (!idle) {
        b[3] = (unsigned char)fd->join.ssid_bytes;
        memcpy(b + 4U, fd->join.ssid, fd->join.ssid_bytes <= 32U ? fd->join.ssid_bytes : 32U);
        memcpy(b + 36U, fd->ap.bssid, 6U);
    }
    b[42] = 1U;
    put16(b + 44U, op);
    put16(b + 46U, basic);
    b[48] = idle ? 0xffU : 0U;
    put16(b + 50U, band == 2U ? 0x004bU : 0x0000U);
    b[52] = band == 2U ? 3U : 1U;
    b[53] = (!idle && fd->join.auth_upper) ? 7U : 0U;
    b[54] = (!idle && fd->join.auth_upper) ? (port_open ? 6U : 7U) : 1U;
    b[55] = (unsigned char)phy;
    b[58] = 4U;
    b[68] = 0U;
    b[69] = (unsigned char)band;
    b[70] = (unsigned char)ch;
    if (use_ht) {
        unsigned sco = fd->peer.ht_op1 & 3U;
        if ((fd->peer.ht_op1 & 4U) && (sco == 1U || sco == 3U)) {
            b[71] = (unsigned char)sco;
            b[80] = (unsigned char)(fd->peer.ht_op1 & 7U);
        }
        if (use_vht && fd->peer.vht_bw == 1U && fd->peer.vht_s1 >= 36U && fd->peer.vht_s1 <= 165U) {
            b[83] = 1U;
            b[84] = fd->peer.vht_s1;
        }
    }
    b[81] = 1U;
    b[82] = 1U;
    put16(b + 86U, basic);
    b[88] = 2U;
    b[89] = 2U;
    b[90] = 4U;
    b[93] = 2U;
    if (use_he && fd->peer.he_op_ok) {
        memcpy(b + 96U, fd->peer.he_op, 6U);
        b[98] |= 1U; /* ER SU Disable (stock heRlmRecHeOperation) */
    }
    return rt_cmd(0x12U, 1U, b, 116U, 0U, NULL, 0U);
}

__attribute__((noinline, minsize)) static int soc3_update_sta(struct chopin_wifi_state *fd, unsigned state, unsigned aid)
{
    unsigned char *b = rt_zero(208U);
    unsigned ch = fd->sta_ch ? fd->sta_ch : 1U;
    unsigned band = ch <= 14U ? 1U : 2U;
    unsigned op = band == 2U ? 0x0ff0U : 0x0fffU;
    unsigned basic = band == 2U ? 0x0150U : 0x000fU;
    unsigned use_ht = (state == 2U && fd->peer.ht) ? 1U : 0U;
    unsigned use_vht = (use_ht && band == 2U && fd->peer.vht) ? 1U : 0U;
    unsigned use_he = (use_ht && fd->peer.he) ? 1U : 0U;
    unsigned phy = band == 2U ? 0x18U : 0x13U;
    if (use_vht) phy |= 0x20U;
    if (use_he) phy |= 0x40U;
    b[0] = 0U; b[1] = 0x41U;
    memcpy(b + 2U, fd->ap.bssid, 6U);
    put16(b + 8U, aid & 0x3fffU); put16(b + 10U, 10U);
    b[13] = (unsigned char)phy;
    put16(b + 14U, op); put16(b + 16U, basic);
    b[18] = 1U;
    b[20] = (unsigned char)state;
    b[21] = (use_ht && fd->peer.ht_mcs0) ? fd->peer.ht_mcs0 : 0xffU;
    b[24] = b[21];
    b[25] = use_ht ? fd->peer.ht_mcs1 : 0U;
    b[54] = 5U; b[55] = 0xffU;
    put16(b + 74U, band == 2U ? 0x004bU : 0x0000U);
    put16(b + 96U, 0xffffU);
    if (use_ht) {
        put16(b + 42U, fd->peer.ht_cap & 0x01efU);
        b[48] = fd->peer.ampdu ? fd->peer.ampdu : 0x17U;
        b[49] = fd->peer.ht_op1 & 7U;
        b[68] = 2U;
        b[76] = 1U;
        b[77] = 1U;
        if (use_he) {
            unsigned he_ba = 64U;
            b[23] = 1U;
            put16(b + 92U, he_ba);
            put16(b + 94U, he_ba);
            memcpy(b + 136U, fd->peer.he_mac, 6U);
            memcpy(b + 142U, fd->peer.he_phy, 11U);
            put16(b + 156U, fd->peer.he_rx_mcs ? fd->peer.he_rx_mcs : 0xfffaU);
            put16(b + 158U, fd->peer.he_tx_mcs ? fd->peer.he_tx_mcs : 0xfffaU);
            put16(b + 160U, 0xffffU); put16(b + 162U, 0xffffU);
            put16(b + 164U, 0xffffU); put16(b + 166U, 0xffffU);
        } else {
            b[92] = 64U;
            b[93] = 64U;
        }
        if (use_vht) {
            put32(b + 56U, fd->peer.vht_cap & 0x038001b0U);
            put16(b + 60U, fd->peer.vht_rx_mcs ? fd->peer.vht_rx_mcs : 0xfffaU);
            put16(b + 64U, fd->peer.vht_tx_mcs ? fd->peer.vht_tx_mcs : 0xfffaU);
        }
    }
    return rt_cmd(0x13U, 1U, b, 208U, 0U, NULL, 0U);
}

static int soc3_pm_connected(struct chopin_wifi_state *fd)
{
    unsigned char *pm = rt_zero(12U);
    unsigned iv = fd->ap.interval ? fd->ap.interval : 100U;
    pm[1] = 1U;
    put16(pm + 2U, fd->aid & 0x3fffU);
    put16(pm + 4U, iv);
    unsigned t16 = mono_ms();
    int rc16 = rt_cmd(0x16U, 1U, pm, 12U, 0U, NULL, 0U);
    unsigned t05 = mono_ms();
    int rc05 = rt_cmd(0x05U, 1U, NULL, 8U, 0U, NULL, 0U);
    IOLog("YW:jcmd t=%u/%u op=pm aid=%u iv=%u rc=%d/%d\n", t16, t05, fd->aid & 0x3fffU, iv, rc16, rc05);
    return rc16 ? rc16 : rc05;
}

static int soc3_add_key(struct chopin_wifi_state *fd, unsigned add, unsigned pairwise,
                        unsigned key_id, const unsigned char *key)
{
    unsigned char *b = rt_zero(64U);
    b[0] = add ? 1U : 0U; b[1] = b[2] = pairwise ? 1U : 0U; b[14] = pairwise ? 5U : 4U;
    memcpy(b + 4U, fd->ap.bssid, 6U);
    b[11] = 4U; b[12] = (unsigned char)key_id; b[13] = add ? 16U : 0U;
    if (add && key) memcpy(b + 16U, key, 16U);
    int rc = rt_cmd(0x07U, 1U, b, 64U, 0U, NULL, 0U);
    lk_wifi_secret_clear(b, 64U);
    return rc;
}

static void soc3_fill_mgmt(struct chopin_wifi_state *fd, unsigned char *p, unsigned fc)
{
    memset(p, 0, 24U); put16(p, fc);
    memcpy(p + 4U, fd->ap.bssid, 6U); memcpy(p + 10U, fd->rt_mac, 6U); memcpy(p + 16U, fd->ap.bssid, 6U);
    put16(p + 22U, (fd->tx_seq++ & 0xfffU) << 4);
}

static int soc3_send_auth(struct chopin_wifi_state *fd)
{
    unsigned char *f = g_tx_pkt;
    soc3_fill_mgmt(fd, f, 0x00b0U);
    put16(f + 24U, 0U); put16(f + 26U, 1U); put16(f + 28U, 0U);
    fd->sta.tx_pid = 32U + ((le16_at(f + 22U) >> 4) % 96U);
    int rc = soc3_tx_mgmt(fd, f, 30U);
    fd->auth_pending = (rc == 0);
    fd->auth_flushed = 0U;
    return rc;
}

__attribute__((noinline, minsize)) static int soc3_send_assoc(struct chopin_wifi_state *fd)
{
    unsigned char *f = g_tx_pkt;
    soc3_fill_mgmt(fd, f, 0x0000U);
    put16(f + 24U, 1U | (fd->ap.capability & 0x0430U)); put16(f + 26U, 10U);
    unsigned n = 28U;
    f[n++] = 0U; f[n++] = (unsigned char)fd->join.ssid_bytes;
    memcpy(f + n, fd->join.ssid, fd->join.ssid_bytes); n += fd->join.ssid_bytes;
    static const unsigned char r2g[16] = {1,8,0x82,0x84,0x8b,0x96,0x0c,0x12,0x18,0x24,50,4,0x30,0x48,0x60,0x6c};
    static const unsigned char r5g[10] = {1,8,0x8c,0x12,0x98,0x24,0xb0,0x48,0x60,0x6c};
    if (fd->sta_ch <= 14U) { memcpy(f + n, r2g, 16U); n += 16U; }
    else { memcpy(f + n, r5g, 10U); n += 10U; }
    if (fd->join.auth_upper && fd->join.rsn_bytes && n + 2U + fd->join.rsn_bytes <= 384U) {
        if (fd->join.rsn[0] != 48U || (unsigned)fd->join.rsn[1] + 2U != fd->join.rsn_bytes) {
            f[n++] = 48U; f[n++] = (unsigned char)fd->join.rsn_bytes;
        }
        memcpy(f + n, fd->join.rsn, fd->join.rsn_bytes); n += fd->join.rsn_bytes;
    }
    /* HT Capabilities IE (45, 26B): 2x2 MIMO MCS 0..15, SGI20/40, LDPC, 40MHz on 2.4G & 5G */
    memset(f + n, 0, 28U);
    f[n] = 45U; f[n + 1U] = 26U;
    put16(f + n + 2U, 0x01efU);
    f[n + 4U] = 0x17U;
    f[n + 5U] = 0xffU; f[n + 6U] = 0xffU;
    n += 28U;
    /* VHT Capabilities IE (191, 12B) on 5 GHz: 80MHz, SGI80, LDPC, 2x2 MCS 0..9 */
    if (fd->sta_ch > 14U) {
        memset(f + n, 0, 14U);
        f[n] = 191U; f[n + 1U] = 12U;
        put32(f + n + 2U, 0x038001b0U);
        put16(f + n + 6U, 0xfffaU);
        put16(f + n + 10U, 0xfffaU);
        n += 14U;
    }
    /* HE Capabilities IE (255/35, 22B) when AP advertises 802.11ax (Wi-Fi 6) */
    if (fd->peer.he) {
        static const unsigned char he_ie[24] = {
            255, 22, 35,
            0x01, 0x00, 0x00, 0x12, 0x00, 0x00,
            0x02, 0x20, 0xcc, 0x12, 0x0d, 0x00, 0xaf, 0xc8, 0x11, 0x00, 0x00,
            0xfa, 0xff, 0xfa, 0xff
        };
        memcpy(f + n, he_ie, 24U);
        if (fd->sta_ch > 14U) f[n + 9U] = 0x04U;
        n += 24U;
    }
    /* WMM Info IE (221, 7B) */
    static const unsigned char wmm_ie[9] = {221, 7, 0x00, 0x50, 0xf2, 0x02, 0x00, 0x01, 0x00};
    memcpy(f + n, wmm_ie, 9U); n += 9U;
    return soc3_tx_mgmt(fd, f, n);
}

static void soc3_sta_fail(struct chopin_wifi_state *fd, int err, unsigned phase)
{
    if (fd->sta.phase == LK_WIFI_STA_DOWN || fd->sta.phase == LK_WIFI_STA_FAILED) return;
    (void)soc3_ch_priv(fd, 0U, fd->sta_ch);
    (void)rt_cmd(0x14U, 1U, NULL, 4U, 0U, NULL, 0U);
    (void)soc3_set_bss_info(fd, 0U, 0U, 1U);
    IOLog("YukinoWIFI: fail ph=%u err=%d\n", phase, err);
    fd->sta.failed_phase = phase; fd->sta.error = err;
    fd->sta.phase = LK_WIFI_STA_FAILED; fd->sta.result = 2U;
    memset(fd->tx_busy, 0, sizeof(fd->tx_busy));
    lk_wifi_secret_clear(fd->ptk, sizeof(fd->ptk));
    lk_wifi_secret_clear(fd->gtk, sizeof(fd->gtk));
    lk_wifi_secret_clear(&fd->join, sizeof(fd->join));
    yukino_wifi_network_station(&fd->sta);
}

static void soc3_send_eapol_msg(struct chopin_wifi_state *fd, unsigned char *buf,
                                unsigned mlen, unsigned kinfo, unsigned klen_field,
                                const unsigned char *replay, unsigned char *mic)
{
    buf[0] = 1U; buf[1] = 3U; put_be16(buf + 2U, mlen - 4U);
    buf[4] = 2U; put_be16(buf + 5U, kinfo); put_be16(buf + 7U, klen_field);
    memcpy(buf + 9U, replay, 8U);
    lk_wifi_wpa_hmac(fd->ptk, 16U, buf, mlen, mic);
    memcpy(buf + 81U, mic, 16U);
    unsigned char *eth = g_tx_pkt;
    memcpy(eth, fd->ap.bssid, 6U); memcpy(eth + 6U, fd->rt_mac, 6U);
    put_be16(eth + 12U, 0x888eU);
    memcpy(eth + 14U, buf, mlen);
    (void)soc3_tx_eth(fd, eth, 14U + mlen, 0U);
}

static void soc3_handle_eapol(struct chopin_wifi_state *fd, const unsigned char *ep, unsigned len)
{
    if (len < 99U || ep[1] != 3U || ep[4] != 2U || !fd->join.auth_upper) return;
    unsigned kinfo = be16_at(ep + 5U), klen = be16_at(ep + 97U);
    if (99U + klen > len || len > 512U) return;
    unsigned char *buf = g_rt_buf, *unw = g_rt_buf + 512U, *mic = g_rt_buf + 1024U;

    if ((kinfo & 0x01c8U) == 0x0088U) {
        unsigned long long t = cnt_now();
        memcpy(buf, fd->rt_mac, 6U); memcpy(buf + 6U, fd->ap.bssid, 6U);
        memcpy(buf + 12U, &t, 8U); memcpy(buf + 20U, ep + 17U, 16U);
        lk_wifi_wpa_hmac(fd->join.pmk, 32U, buf, 36U, mic); memcpy(fd->snonce, mic, 20U);
        buf[0] ^= 0x5aU;
        lk_wifi_wpa_hmac(fd->join.pmk, 32U, buf, 36U, mic); memcpy(fd->snonce + 20U, mic, 12U);
        lk_wifi_wpa_ptk(fd->join.pmk, fd->ap.bssid, fd->rt_mac, ep + 17U, fd->snonce, fd->ptk);

        memset(buf, 0, 256U);
        unsigned rsn_len = fd->join.rsn_bytes;
        if (rsn_len) {
            if (fd->join.rsn[0] != 48U || (unsigned)fd->join.rsn[1] + 2U != rsn_len) {
                buf[99] = 48U; buf[100] = (unsigned char)rsn_len;
                memcpy(buf + 101U, fd->join.rsn, rsn_len); rsn_len += 2U;
            } else {
                memcpy(buf + 99U, fd->join.rsn, rsn_len);
            }
        }
        memcpy(buf + 17U, fd->snonce, 32U);
        put_be16(buf + 97U, rsn_len);
        soc3_send_eapol_msg(fd, buf, 99U + rsn_len, 0x010aU, 16U, ep + 9U, mic);
        fd->eapol_step = 2U;
    } else if ((kinfo & 0x01c8U) == 0x01c8U && fd->eapol_step >= 2U) {
        memcpy(buf, ep, len); memset(buf + 81U, 0, 16U);
        lk_wifi_wpa_hmac(fd->ptk, 16U, buf, len, mic);
        if (memcmp(mic, ep + 81U, 16U) != 0) return;
        unsigned ulen = 512U;
        if (klen >= 24U && lk_wifi_wpa_unwrap(fd->ptk + 16U, ep + 99U, klen, unw, &ulen) == 0) {
            for (unsigned off = 0; off + 8U <= ulen; ) {
                unsigned tl = unw[off + 1U];
                if (unw[off] == 0xddU && tl >= 22U && off + 2U + tl <= ulen &&
                    !memcmp(unw + off + 2U, "\x00\x0f\xac\x01", 4U)) {
                    fd->gtk_id = unw[off + 6U] & 3U;
                    fd->gtk_len = (unsigned char)((tl - 6U) <= 32U ? (tl - 6U) : 16U);
                    memcpy(fd->gtk, unw + off + 8U, fd->gtk_len);
                    break;
                }
                if (!tl) break;
                off += 2U + tl;
            }
        }
        memset(buf, 0, 99U);
        soc3_send_eapol_msg(fd, buf, 99U, 0x030aU, 0U, ep + 9U, mic);
        udelay_cnt(5000U);
        (void)soc3_add_key(fd, 1U, 1U, 0U, fd->ptk + 32U);
        if (fd->gtk_len >= 16U) (void)soc3_add_key(fd, 1U, 0U, fd->gtk_id, fd->gtk);
        int r_bss = soc3_set_bss_info(fd, 1U, 1U, 0U);
        int r_pm = r_bss ? r_bss : soc3_pm_connected(fd);
        if (r_pm) {
            lk_wifi_secret_clear(g_rt_buf, 1056U);
            soc3_sta_fail(fd, r_pm, LK_WIFI_STA_KEYS);
            return;
        }
        fd->eapol_step = 4U;
        fd->run_ms = mono_ms(); fd->run_hb_idx = 0U;
        fd->sta.phase = LK_WIFI_STA_RUN; fd->sta.result = 1U; fd->sta.error = 0;
        __atomic_store_n(&g_wifi_run_ready, 1U, __ATOMIC_RELEASE);
        IOLog("YukinoWIFI: WPA2 RUN\n");
        yukino_wifi_network_station(&fd->sta);
    }
    lk_wifi_secret_clear(g_rt_buf, 1056U);
}

static void soc3_deliver_eth(struct chopin_wifi_state *fd, unsigned eth_len)
{
    if (be16_at(g_rx_eth + 12U) == 0x888eU) soc3_handle_eapol(fd, g_rx_eth + 14U, eth_len - 14U);
    else if (fd->sta.phase == LK_WIFI_STA_RUN) {
        fd->last_rx_ms = mono_ms();
        fd->sta.rx = ++fd->rx_data;
        yukino_wifi_network_input(g_rx_eth, eth_len);
    }
}

__attribute__((noinline)) static void soc3_handle_sta_rx(struct chopin_wifi_state *fd,
                                                         const volatile unsigned char *rb)
{
    unsigned rxd0 = le32_at(rb), rxd1 = le32_at(rb + 4U), rxd2 = le32_at(rb + 8U);
    unsigned ptype = (rxd0 >> 27) & 0x1fU;
    unsigned software_frame = ((rxd0 >> 16) & SOC3_RX_SW_TYPE_MASK) == SOC3_RX_SW_FRAME;
    if (ptype != 2U && !software_frame) return;
    if (software_frame && ((rxd1 & 0x0e000000U) || (rxd2 & 0x01800000U))) return;
    unsigned blen = rxd0 & 0xffffU;
    if (blen < 38U || blen > 2400U) return;
    /* Connac2x RXD v2 (nic_rxd_v2_fill_rfb / nic_rxd_v2_get_HdrTrans):
     * gv = rxd1[15:11] (G1=16B, G2=8B, G3=8B, G4=16B, G5=72B),
     * ho = (rxd2 >> 13) & 6, hdr_trans = (rxd2 >> 13) & 1. */
    unsigned gv = (rxd1 >> 11) & 0x1fU;
    unsigned ho = (rxd2 >> 13) & 6U;
    unsigned off = 24U + ((gv & 8U) ? 16U : 0U) + ((gv & 1U) ? 16U : 0U) +
                   ((gv & 2U) ? 8U : 0U) + ((gv & 4U) ? 8U : 0U) +
                   ((gv & 16U) ? 72U : 0U) + ho;
    if (off + 14U > blen) return;
    unsigned plen = blen - off;
    const volatile unsigned char *p = rb + off;
    unsigned translated = (rxd2 >> 13) & 1U;
    if (software_frame && (translated || plen < 24U || (p[0] & 0x0fU)))
        return;
    fd->sta.rx_packets++;

    if (translated) {
        if (plen <= 1600U) {
            g_rx_eth = g_rx_eth_raw + ((unsigned long)p & 7UL);
            io_copy(g_rx_eth, p, plen);
            soc3_deliver_eth(fd, plen);
        }
        return;
    }
    if (plen < 24U) return;
    unsigned ftype = (p[0] >> 2) & 3U, fsub = (p[0] >> 4) & 0xfU;

    if (ftype == 0U) {
        if (fsub == 8U && fd->sta.phase == LK_WIFI_STA_RUN && !memcmp((const void *)(p + 16U), fd->ap.bssid, 6U)) {
            fd->bcn_cnt++;
            fd->last_bcn_ms = mono_ms();
            unsigned chh = rb[13];
            if (chh) fd->last_bcn_ch = chh;
            return;
        }
        if (memcmp((const void *)(p + 4U), fd->rt_mac, 6U) || memcmp((const void *)(p + 16U), fd->ap.bssid, 6U))
            return;
        if (fsub == 0xbU && fd->sta.phase == LK_WIFI_STA_AUTH && plen >= 30U) {
            if (memcmp((const void *)(p + 10U), fd->ap.bssid, 6U) ||
                le16_at(p + 24U) != 0U || le16_at(p + 26U) != 2U)
                return;
            unsigned st = le16_at(p + 28U);
            fd->sta.rx_auth++; fd->sta.rx_management_status = st;
            if (st) { soc3_sta_fail(fd, -(int)st, LK_WIFI_STA_AUTH); return; }
            fd->auth_pending = fd->auth_flushed = 0U;
            int peer_rc = soc3_update_sta(fd, 1U, 0U);
            if (peer_rc) { soc3_sta_fail(fd, peer_rc, LK_WIFI_STA_AUTH); return; }
            fd->sta.phase = LK_WIFI_STA_ASSOC; fd->retry_cnt = 0U; fd->retry_ts = cnt_now();
            int rc = soc3_send_assoc(fd);
            if (rc) {
                soc3_sta_fail(fd, rc, LK_WIFI_STA_ASSOC);
                return;
            }
            yukino_wifi_network_station(&fd->sta);
        } else if (fsub == 0x1U && fd->sta.phase == LK_WIFI_STA_ASSOC && plen >= 30U) {
            unsigned st = le16_at(p + 26U), aid = le16_at(p + 28U) & 0x3fffU;
            fd->sta.rx_management_status = st;
            if (st) { soc3_sta_fail(fd, -(int)st, LK_WIFI_STA_ASSOC); return; }
            if (plen > 30U) soc3_parse_peer_ies(fd, p + 30U, plen - 30U);
            IOLog("YW:phy ht=%u vht=%u he=%u op1=%x bw=%u s1=%u mcs=%02x/%02x\n",
                  fd->peer.ht, fd->peer.vht, fd->peer.he, fd->peer.ht_op1, fd->peer.vht_bw, fd->peer.vht_s1,
                  fd->peer.ht_mcs0, fd->peer.ht_mcs1);
            fd->aid = fd->sta.aid = aid;
            unsigned port_open = fd->join.auth_upper ? 0U : 1U;
            unsigned t_bss = mono_ms();
            int r_bss = soc3_set_bss_info(fd, 1U, port_open, 0U);
            IOLog("YW:jcmd t=%u op=bss conn=1 port=%u ch=%u rc=%d\n", t_bss, port_open, fd->sta_ch, r_bss);
            if (r_bss) { soc3_sta_fail(fd, r_bss, LK_WIFI_STA_ASSOC); return; }
            unsigned t_sta = mono_ms();
            int r_sta = soc3_update_sta(fd, 2U, aid);
            IOLog("YW:jcmd t=%u op=sta st=2 aid=%u ch=%u rc=%d\n", t_sta, aid, fd->sta_ch, r_sta);
            if (r_sta) { soc3_sta_fail(fd, r_sta, LK_WIFI_STA_ASSOC); return; }
            unsigned t_crel = mono_ms();
            int r_crel = soc3_ch_priv(fd, 0U, fd->sta_ch);
            IOLog("YW:jcmd t=%u op=crel ch=%u tk=%u rc=%d\n", t_crel, fd->sta_ch, fd->ch_tok, r_crel);
            if (r_crel) { soc3_sta_fail(fd, r_crel, LK_WIFI_STA_ASSOC); return; }
            if (fd->join.auth_upper) {
                fd->sta.phase = LK_WIFI_STA_KEYS; fd->eapol_step = 1U; fd->sta_ts = cnt_now();
            } else {
                int r_pm = soc3_pm_connected(fd);
                if (r_pm) { soc3_sta_fail(fd, r_pm, LK_WIFI_STA_ASSOC); return; }
                fd->run_ms = mono_ms();
                fd->run_hb_idx = 0U;
                fd->sta.phase = LK_WIFI_STA_RUN; fd->sta.result = 1U; fd->sta.error = 0;
                __atomic_store_n(&g_wifi_run_ready, 1U, __ATOMIC_RELEASE);
                IOLog("YukinoWIFI: Open RUN AID=%u\n", aid);
            }
            yukino_wifi_network_station(&fd->sta);
        } else if ((fsub == 0xcU || fsub == 0xaU) && fd->sta.phase >= LK_WIFI_STA_ASSOC) {
            unsigned rsn = (plen >= 26U) ? le16_at(p + 24U) : 0xffffU;
            IOLog("YW:deauth ph=%u sub=%x rsn=%u\n", fd->sta.phase, fsub, rsn);
            soc3_sta_fail(fd, -54, fd->sta.phase);
        }
    } else if (ftype == 2U && (p[1] & 2U)) {
        if (memcmp((const void *)(p + 10U), fd->ap.bssid, 6U)) return;
        unsigned hlen = ((fsub & 8U) ? 26U : 24U) + (((p[1] & 0x40U) && plen > 34U) ? 8U : 0U);
        if (hlen + 8U > plen || p[hlen] != 0xaaU || p[hlen + 1U] != 0xaaU || p[hlen + 2U] != 3U) return;
        unsigned bl = plen - (hlen + 8U);
        if (bl + 14U > 1600U) return;
        g_rx_eth = g_rx_eth_raw;
        io_copy(g_rx_eth, p + 4U, 6U); io_copy(g_rx_eth + 6U, p + 16U, 6U);
        g_rx_eth[12] = p[hlen + 6U]; g_rx_eth[13] = p[hlen + 7U];
        io_copy(g_rx_eth + 14U, p + hlen + 8U, bl);
        soc3_deliver_eth(fd, 14U + bl);
    }
}

/* Called only outside drain_rx_rings: the triggering RX entry must already
 * be recycled before waiting for the next grant. Keep the join deadline. */
static int soc3_begin_auth(struct chopin_wifi_state *fd, unsigned refresh)
{
    int rc;
    fd->sta.phase = LK_WIFI_STA_CONFIG;
    fd->ch_granted = fd->sta.channel_grant = fd->sta.channel_ack = 0U;
    fd->sta.channel_firmware_status = 0U;
    if (refresh) {
        fd->sta.failed_command = LK_WIFI_STA_CH_RELEASE;
        if ((rc = soc3_ch_priv(fd, 0U, fd->sta_ch))) return rc;
        fd->sta.failed_command = LK_WIFI_STA_PEER_REMOVE;
        if ((rc = rt_cmd(0x14U, 1U, NULL, 4U, 0U, NULL, 0U))) return rc;
        fd->sta.failed_command = LK_WIFI_STA_BSS_IDLE;
        if ((rc = soc3_set_bss_info(fd, 0U, 0U, 1U))) return rc;
    }
    fd->sta.failed_command = LK_WIFI_STA_BSS;
    if ((rc = soc3_set_bss_info(fd, 0U, 0U, 0U))) return rc;
    fd->sta.failed_command = LK_WIFI_STA_PEER;
    if ((rc = soc3_update_sta(fd, 0U, 0U))) return rc;
    fd->sta.failed_command = LK_WIFI_STA_CH_REQUEST;
    if ((rc = soc3_ch_priv(fd, 1U, fd->sta_ch))) return rc;
    fd->sta.channel_ack = 1U;
    unsigned long long ts = cnt_now(), dt = us_to_ticks(500000U);
    while (!fd->ch_granted && (cnt_now() - ts) < dt) {
        if (!drain_rx_rings(fd, 32U))
            udelay_cnt(200U);
    }
    if (!fd->ch_granted) return -60;
    fd->sta.failed_command = 0U;
    fd->retry_ts = cnt_now();
    if (!refresh)
        fd->sta_ts = fd->retry_ts;
    else if (fd->retry_ts - fd->sta_ts >= us_to_ticks(4000000U))
        return -60;
    fd->sta.phase = LK_WIFI_STA_AUTH;
    return soc3_send_auth(fd);
}

int yukino_wifi_runtime_poll(struct lk_wifi_probe *s)
{
    struct chopin_wifi_state *fd = &g_fd;
    if (!fd->ready)
        return 0;
    if (!(rd32(fd->va[13] + 0x0120U) & 2U)) {
        IOLog("YW:wfdma_slp dm=%x w0=%x\n", rd32(fd->va[13] + 0x0120U), rd32(fd->wf + 0x0208U));
        soc3_rearm_wfdma0(fd);
    }
    unsigned w = drain_rx_rings(fd, 512U);
    if (s)
        s->runtime_events += w;
    if (fd->scan_active && (cnt_now() - fd->scan_ts) >= us_to_ticks(6000000U)) {
        unsigned ios = fd->scan_ios;
        unsigned recv = fd->scan_received;
        fd->scan_active = 0U;
        fd->scan_ios = 0U;
        if (ios)
            yukino_wifi_network_scan_complete(0, 0U, recv);
    }
    if (fd->sta.phase == LK_WIFI_STA_AUTH || fd->sta.phase == LK_WIFI_STA_ASSOC) {
        unsigned long long now = cnt_now();
        if ((now - fd->sta_ts) >= us_to_ticks(4000000U)) {
            soc3_sta_fail(fd, -60, fd->sta.phase);
        } else if (fd->sta.phase == LK_WIFI_STA_AUTH && fd->auth_flushed && !fd->auth_recovered) {
            fd->auth_recovered = 1U;
            fd->auth_flushed = 0U;
            int rc = soc3_begin_auth(fd, 1U);
            if (rc)
                soc3_sta_fail(fd, rc, LK_WIFI_STA_AUTH);
            else
                yukino_wifi_network_station(&fd->sta);
        } else if ((now - fd->retry_ts) >= us_to_ticks(500000U) && fd->retry_cnt < 5U &&
                   (fd->sta.phase != LK_WIFI_STA_AUTH || !fd->auth_pending ||
                    (now - fd->retry_ts) >= us_to_ticks(2400000U))) {
            /* Allow the observed ~2100 ms flush to arrive. A lost TX_DONE
             * still permits a retry before the original four-second limit. */
            fd->retry_cnt++;
            fd->retry_ts = now;
            int rc = fd->sta.phase == LK_WIFI_STA_AUTH ? soc3_send_auth(fd) : soc3_send_assoc(fd);
            if (rc)
                soc3_sta_fail(fd, rc, fd->sta.phase);
        }
    } else if (fd->sta.phase == LK_WIFI_STA_KEYS) {
        if ((cnt_now() - fd->sta_ts) >= us_to_ticks(10000000U))
            soc3_sta_fail(fd, -60, LK_WIFI_STA_KEYS);
    } else if (fd->sta.phase == LK_WIFI_STA_RUN && fd->run_ms) {
        unsigned now = mono_ms();
        unsigned el = now - fd->run_ms;
        if (fd->run_hb_idx < 8U) {
            static const unsigned hb_marks[8] = {10000U, 20000U, 30000U, 40000U, 45000U, 60000U, 90000U, 120000U};
            if (el >= hb_marks[fd->run_hb_idx]) {
                IOLog("YW:hb#%u t=%u dt=%u ph=%u ch=%u bch=%u aid=%u tx=%u rx=%u rxp=%u bcn=%u ltx=%u lrx=%u lbcn=%u ev1=%08x rev=%u/%u/%u/%u abs=%u\n",
                      fd->run_hb_idx, now, el, fd->sta.phase, fd->sta_ch, fd->last_bcn_ch, fd->aid,
                      fd->tx_data, fd->rx_data, fd->sta.rx_packets, fd->bcn_cnt,
                      fd->last_tx_ms, fd->last_rx_ms, fd->last_bcn_ms, fd->rt_ev1,
                      fd->run_ev_tot[0], fd->run_ev_tot[1], fd->run_ev_tot[2], fd->run_ev_tot[3],
                      fd->bss_absent_flag);
                fd->run_hb_idx++;
            }
        }
        unsigned last_act = fd->last_rx_ms > fd->last_bcn_ms ? fd->last_rx_ms : fd->last_bcn_ms;
        if (!last_act) last_act = fd->run_ms;
        unsigned w0_cur = rd32(fd->wf + 0x0208U);
        unsigned rx_stall_fast = ((w0_cur & 8U) && fd->last_tx_ms && (now - fd->last_tx_ms) <= 2000U &&
                                  (now - last_act) >= 4000U);
        if ((now - fd->wdog_ms) >= 8000U &&
            ((fd->tx_full_ms && (now - fd->tx_full_ms) >= 3000U) ||
             rx_stall_fast)) {
            fd->wdog_ms = now;
            unsigned txw = (rd32(fd->wf + 0x130cU) == ((fd->dtxi + 1U) & SOC3_TX0_MASK));
            IOLog("YW:wdog w0=%x r0=%u/%u t0=%u/%u st=%u/%u txw=%u\n",
                  w0_cur, fd->rxi[0] & SOC3_RX0_MASK, rd32(fd->wf + 0x050cU),
                  fd->dtxi, rd32(fd->wf + 0x130cU), fd->tx_busy_stall, fd->txfd_freed, txw);
            soc3_rearm_wfdma0(fd);
            fd->last_bcn_ms = now;
            if (txw)
                soc3_sta_fail(fd, -60, LK_WIFI_STA_RUN);
        }
    }
    if (w)
        return 2;
    return (fd->scan_active || fd->sta.phase == LK_WIFI_STA_AUTH ||
            fd->sta.phase == LK_WIFI_STA_ASSOC || fd->sta.phase == LK_WIFI_STA_KEYS) ? 1 : 0;
}

int yukino_wifi_runtime_join(struct lk_wifi_probe *s, const struct lk_wifi_join *j, const struct lk_wifi_bss *ap)
{
    (void)s;
    struct chopin_wifi_state *fd = &g_fd;
    if (!fd->ready || !j || !ap || !ap->channel)
        return -22;
    if (fd->scan_active) {
        unsigned char c1b[4] = { fd->scan_seq, 0U, 0U, 0U };
        (void)rt_cmd(0x1bU, 1U, c1b, 4U, 0U, NULL, 0U);
        unsigned long long cts = cnt_now(), cdt = us_to_ticks(200000U);
        while (fd->scan_active && (cnt_now() - cts) < cdt) {
            if (!drain_rx_rings(fd, 32U))
                udelay_cnt(200U);
        }
        fd->scan_active = 0U;
    }
    if (fd->sta.phase == LK_WIFI_STA_RUN)
        yukino_wifi_runtime_disconnect();
    fd->join = *j;
    fd->ap = *ap;
    fd->sta_ch = ap->channel;
    fd->aid = 0U;
    fd->eapol_step = 0U;
    fd->tx_data = 0U;
    fd->rx_data = 0U;
    fd->ch_granted = 0U;
    fd->auth_pending = fd->auth_flushed = fd->auth_recovered = 0U;
    fd->retry_cnt = 0U;
    fd->run_ms = 0U; fd->run_hb_idx = 0U;
    fd->last_rx_ms = 0U; fd->last_tx_ms = 0U; fd->last_bcn_ms = 0U; fd->last_bcn_ch = 0U; fd->bcn_cnt = 0U;
    fd->run_ev_tot[0] = fd->run_ev_tot[1] = fd->run_ev_tot[2] = fd->run_ev_tot[3] = 0U;
    fd->run_ev_log[0] = fd->run_ev_log[1] = fd->run_ev_log[2] = fd->run_ev_log[3] = 0U;
    fd->bss_absent_flag = 0U;
    fd->tx_full_ms = 0U;
    fd->wdog_ms = 0U;
    memset(&fd->peer, 0, sizeof(fd->peer));
    memset(fd->tx_busy, 0, sizeof(fd->tx_busy));
    if (ap->ie_bytes) soc3_parse_peer_ies(fd, ap->ies, ap->ie_bytes);
    memset(&fd->sta, 0, sizeof(fd->sta));
    fd->sta.phase = LK_WIFI_STA_CONFIG;
    fd->sta.channel = ap->channel;
    fd->sta.rssi = ap->rssi;
    fd->sta.auth_upper = j->auth_upper;
    fd->sta.ssid_bytes = j->ssid_bytes;
    memcpy(fd->sta.ssid, j->ssid, j->ssid_bytes);
    memcpy(fd->sta.bssid, ap->bssid, 6U);
    yukino_wifi_network_station(&fd->sta);

    int ra = soc3_begin_auth(fd, 0U);
    IOLog("YukinoWIFI: join ch=%u auth=%u rc=%d\n", ap->channel, j->auth_upper, ra);
    if (ra)
        soc3_sta_fail(fd, ra, fd->sta.phase);
    else
        yukino_wifi_network_station(&fd->sta);
    return 0;
}

void yukino_wifi_runtime_disconnect(void)
{
    struct chopin_wifi_state *fd = &g_fd;
    if (!fd->ready)
        return;
    if (fd->sta.phase >= LK_WIFI_STA_AUTH && fd->sta.phase <= LK_WIFI_STA_RUN) {
        soc3_fill_mgmt(fd, g_tx_pkt, 0x00c0U);
        put16(g_tx_pkt + 24U, 3U);
        (void)soc3_tx_mgmt(fd, g_tx_pkt, 26U);
        (void)soc3_add_key(fd, 0U, 1U, 0U, NULL);
        (void)soc3_add_key(fd, 0U, 0U, fd->gtk_id, NULL);
        (void)rt_cmd(0x17U, 1U, NULL, 4U, 0U, NULL, 0U);
        (void)rt_cmd(0x14U, 1U, NULL, 4U, 0U, NULL, 0U);
        (void)soc3_set_bss_info(fd, 0U, 0U, 1U);
        (void)soc3_ch_priv(fd, 0U, fd->sta_ch);
    }
    memset(fd->tx_busy, 0, sizeof(fd->tx_busy));
    lk_wifi_secret_clear(fd->ptk, sizeof(fd->ptk));
    lk_wifi_secret_clear(fd->gtk, sizeof(fd->gtk));
    lk_wifi_secret_clear(&fd->join, sizeof(fd->join));
    __atomic_store_n(&g_wifi_run_ready, 0U, __ATOMIC_RELEASE);
    memset(&fd->sta, 0, sizeof(fd->sta));
    fd->sta.phase = LK_WIFI_STA_DOWN;
    fd->sta.voluntary = 1U;
    yukino_wifi_network_station(&fd->sta);
}

int yukino_wifi_runtime_output(const void *frame, unsigned len)
{
    struct chopin_wifi_state *fd = &g_fd;
    if (!fd->ready || fd->sta.phase != LK_WIFI_STA_RUN || !frame || len < 14U || len > 1514U)
        return -6;
    int rc = soc3_tx_eth(fd, (const unsigned char *)frame, len, fd->join.auth_upper != 0U);
    if (rc == 0) {
        fd->last_tx_ms = mono_ms();
        fd->tx_data++;
        fd->sta.tx = fd->tx_data;
    }
    return rc;
}

int yukino_wifi_runtime_tx_paused(void)
{
    return g_fd.bss_absent_flag != 0U;
}

void yukino_wifi_runtime_data_counts(unsigned *tx, unsigned *rx)
{
    struct chopin_wifi_state *fd = &g_fd;
    if (tx) *tx = fd->tx_data;
    if (rx) *rx = fd->rx_data;
}

int yukino_wifi_board_stop(void)
{
    struct chopin_wifi_state *fd = &g_fd;
    if (!fd->ready)
        return 0;
    fd->ready = 0U;
    fd->enabled = 0U;
    if (fd->va[8]) {
        rmw32(fd->va[8] + 0x01a4U, 1U, 0U);
        wr32(fd->va[8] + 0x01a0U, 0U);
    }
    return 0;
}

int lk_wifi_scan_ios(const struct lk_wifi_bss *b, void *bytes, unsigned capacity, unsigned *used)
{
    if (!b || !bytes || !used || capacity < LK_WIFI_SCAN_IOS_BYTES ||
        b->channel < 1U || b->channel > 165U || b->ssid_bytes > 32U ||
        b->rate_count > 15U || b->ie_bytes > 1024U)
        return 22;
    unsigned char *p = (unsigned char *)bytes;
    memset(p, 0, LK_WIFI_SCAN_IOS_BYTES);
    put32(p, 1U);
    put32(p + 4U, 1U);
    put32(p + 8U, b->channel);
    put32(p + 12U, b->channel <= 14U ? 10U : 18U); /* 20MHz | 2GHz/5GHz */
    put16(p + 18U, (unsigned)-127);
    put16(p + 22U, (unsigned)b->rssi);
    put16(p + 24U, b->interval);
    put16(p + 26U, b->capability);
    memcpy(p + 28U, b->bssid, 6U);
    p[34] = (unsigned char)b->rate_count;
    for (unsigned i = 0; i < b->rate_count; ++i)
        put32(p + 36U + 4U * i, b->rates[i]);
    p[96] = (unsigned char)b->ssid_bytes;
    memcpy(p + 97U, b->ssid, b->ssid_bytes);
    put16(p + 138U, b->ie_bytes);
    memcpy(p + 140U, b->ies, b->ie_bytes);
    *used = LK_WIFI_SCAN_IOS_BYTES;
    return 0;
}

void yukino_chopin_wifi_set_net_rc(int rc)
{
    g_fd.net_rc = rc;
}

void yukino_chopin_connsys_probe(char *buf, size_t cap)
{
    if (!buf || !cap)
        return;
    DTEntry node;
    const void *dtv = NULL;
    unsigned dtl = 0;
    if (SecureDTLookupEntry(NULL, "/yukino-storage", &node) != kSuccess ||
        SecureDTGetProperty(node, "compatible", &dtv, &dtl) != kSuccess ||
        dtl != sizeof("mediatek,mt6893-ufshci") ||
        memcmp(dtv, "mediatek,mt6893-ufshci", dtl) != 0) {
        snprintf(buf, cap, "st=9 err=0 qemu-skip");
        return;
    }
    struct chopin_wifi_state *fd = &g_fd;
    struct lk_wifi_network_status ns;
    yukino_wifi_network_status(&ns);
    unsigned br_r = 0, br_c = 0, br_d = 0;
    chopin_bluetooth_bridge_stats(&br_r, &br_c, &br_d);
    snprintf(buf, cap,
             "st=%u err=%d aid=%08x mcu=%08x rf=%x en0=%d io=%u/%u/%u/%u\n"
             "FWDL st=%u err=%d sec=%u/%u sy=%08x eh=%08x:%08x cal=%08x ph=%u/%u/%u:%x\n"
             "RT cap=%d sc=%d pc=%08x r0=%u(%08x) r1=%u bcn=%u ev=%x/%x ss=%s\n"
             "BT %s tx=%u rx=%u br=%u/%u/%u e=%u",
             fd->stage, fd->probe_err, fd->aid, fd->wf_mcu, fd->rf_dbg, fd->net_rc,
             ns.gets, ns.sets, ns.scans, ns.last_type,
             fd->st, fd->err, fd->sec, fd->total_sec, fd->sy, fd->eh0, fd->eh1,
             fd->phy_cal, fd->phy_idle, fd->phy_idle5, fd->phy_idle11, fd->phy_md,
             fd->rt_cap,
             fd->rt_sc, fd->rt_id, fd->rt_r0, fd->rt_r0h, fd->rt_r1, fd->rt_bcn, fd->rt_ev0, fd->rt_ev1,
             fd->rt_ssid[0] ? fd->rt_ssid : "-",
             fd->bt_stat[0] ? fd->bt_stat : "not_run",
             fd->bt_tx_cnt, fd->bt_rx_cnt, br_r, br_c, br_d, fd->bt_err);
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
