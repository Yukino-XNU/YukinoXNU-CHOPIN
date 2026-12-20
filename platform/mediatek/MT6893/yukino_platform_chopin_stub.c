#include <lk/xnu_buttons.h>
#include <lk/xnu_touch.h>
#include <string.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

extern unsigned long ml_io_map(unsigned long phys, unsigned long size);
extern int ml_set_interrupts_enabled(int enable);
extern void *IOMalloc(size_t size);
extern void IOFree(void *address, size_t size);
extern void IOSleep(unsigned int milliseconds);
extern int kernel_thread_start(void (*continuation)(void *, int), void *parameter, void **new_thread);
extern void thread_deallocate(void *thread);
extern int printf(const char *fmt, ...);
extern int snprintf(char *str, size_t size, const char *format, ...);
extern void yukino_ui_power(const char *a, const char *b);
extern int chopin_plist_rc;
static lk_u64 chopin_fw_phys, chopin_fw_size;
void yukino_touch_set_fw_reg(lk_u64 phys, lk_u64 size)
{
    chopin_fw_phys = phys;
    chopin_fw_size = size;
}

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static inline lk_u32 rd32(lk_uptr a) { return *(volatile lk_u32 *)a; }
static inline void wr32(lk_uptr a, lk_u32 v)
{
    __asm__ volatile("dmb oshst" ::: "memory");
    *(volatile lk_u32 *)a = v;
    __asm__ volatile("dsb osh" ::: "memory");
}

static lk_u64 nvt_time_us(void)
{
    lk_u64 t, h;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(h));
    return h ? (t / h) * 1000000ULL + (t % h) * 1000000ULL / h : 0ULL;
}

/* ---------- Buttons (kp@10010000 + pwrap@10026000 PMIF_SPI SWINF_2 -> MT6359) ---------- */
#define CHOPIN_KP_PHYS          0x10010000UL
#define CHOPIN_PWRAP_PHYS       0x10026000UL
#define MT6359_HWCID_ADDR       0x0008U
#define MT6359_TOPSTATUS_ADDR   0x002AU

static lk_uptr chopin_kp_va, chopin_pwrap_va;
static int chopin_pmic_ok;
static lk_u16 chopin_pwr_idle = 2U;
static lk_u16 chopin_home_idle = 8U;
static lk_u16 chopin_hwcid, chopin_top_init;
static lk_u32 chopin_swinf_off = 0xC80U;
static volatile lk_u32 chopin_pwrap_lock;

static inline int pwrap_spin_lock(void)
{
    int irq = ml_set_interrupts_enabled(0);
    while (__atomic_exchange_n(&chopin_pwrap_lock, 1U, __ATOMIC_ACQUIRE) != 0U) {
        (void)ml_set_interrupts_enabled(irq);
        __asm__ volatile("yield" ::: "memory");
        irq = ml_set_interrupts_enabled(0);
    }
    return irq;
}

static inline void pwrap_spin_unlock(int irq)
{
    __atomic_store_n(&chopin_pwrap_lock, 0U, __ATOMIC_RELEASE);
    (void)ml_set_interrupts_enabled(irq);
}

static lk_uptr chopin_pwrap_map(void)
{
    lk_uptr va = __atomic_load_n(&chopin_pwrap_va, __ATOMIC_ACQUIRE);
    if (!va) {
        lk_uptr mapped = (lk_uptr)ml_io_map(CHOPIN_PWRAP_PHYS, 4096UL);
        lk_uptr expected = 0;
        if (mapped) {
            (void)__atomic_compare_exchange_n(&chopin_pwrap_va, &expected, mapped,
                0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
        }
        va = __atomic_load_n(&chopin_pwrap_va, __ATOMIC_ACQUIRE);
    }
    return va;
}

static int pmif_spi_read16_locked(lk_uptr pwrap_va, lk_u32 ch_off, lk_u32 addr, lk_u16 *out)
{
    if (!pwrap_va || !out) return -1;
    /* Official chopin-r-oss mt6885_regs (PWRAP_CAP_ARB_V3):
     * +0x00 SWINF_2_ACC (0xC80), +0x04 WDATA_31_0 (0xC84), +0x14 RDATA_31_0 (0xC94),
     * +0x24 VLD_CLR (0xCA4), +0x28 STA (0xCA8, FSM = (sta >> 1) & 7). */
    for (int i = 0; i < 10000; ++i) {
        lk_u32 fsm = (rd32(pwrap_va + ch_off + 0x28U) >> 1) & 7U;
        if (fsm == 6U) { wr32(pwrap_va + ch_off + 0x24U, 1U); continue; }
        if (fsm == 0U) break;
        if (i == 9999) return -1;
    }
    wr32(pwrap_va + ch_off, addr & 0xFFFFU);
    for (int i = 0; i < 10000; ++i) {
        lk_u32 fsm = (rd32(pwrap_va + ch_off + 0x28U) >> 1) & 7U;
        if (fsm == 6U) {
            *out = (lk_u16)(rd32(pwrap_va + ch_off + 0x14U) & 0xFFFFU);
            wr32(pwrap_va + ch_off + 0x24U, 1U);
            return 0;
        }
    }
    return -1;
}

static int pmif_spi_write16_locked(lk_uptr pwrap_va, lk_u32 ch_off, lk_u32 addr, lk_u16 val)
{
    if (!pwrap_va) return -1;
    for (int i = 0; i < 10000; ++i) {
        lk_u32 fsm = (rd32(pwrap_va + ch_off + 0x28U) >> 1) & 7U;
        if (fsm == 6U) { wr32(pwrap_va + ch_off + 0x24U, 1U); continue; }
        if (fsm == 0U) break;
        if (i == 9999) return -1;
    }
    wr32(pwrap_va + ch_off + 0x04U, (lk_u32)val & 0xFFFFU);
    __asm__ volatile("dmb oshst" ::: "memory");
    wr32(pwrap_va + ch_off, (1U << 29) | (addr & 0xFFFFU));
    __asm__ volatile("dsb osh" ::: "memory");
    for (int i = 0; i < 10000; ++i) {
        lk_u32 fsm = (rd32(pwrap_va + ch_off + 0x28U) >> 1) & 7U;
        if (fsm == 0U) return 0;
    }
    return -1;
}

static int chopin_pwrap_probe_locked(lk_uptr pwrap_va)
{
    if (!pwrap_va) return -1;
    if (chopin_pmic_ok) return 0;
    static const lk_u32 chs[2] = {0xC80U, 0x880U};
    lk_u16 hwcid = 0, top = 0;
    for (int c = 0; c < 2; ++c) {
        if (!pmif_spi_read16_locked(pwrap_va, chs[c], MT6359_HWCID_ADDR, &hwcid) &&
            hwcid != 0U && hwcid != 0xFFFFU &&
            !pmif_spi_read16_locked(pwrap_va, chs[c], MT6359_TOPSTATUS_ADDR, &top)) {
            chopin_swinf_off = chs[c];
            chopin_pmic_ok = 1;
            chopin_pwr_idle = top & 2U;
            chopin_home_idle = top & 8U;
            chopin_hwcid = hwcid;
            chopin_top_init = top;
            return 0;
        }
    }
    return -1;
}

int yukino_pwrap_read16(lk_u32 addr, lk_u16 *out)
{
    if (!out || addr > 0xFFFFU) return -1;
    lk_uptr pwrap_va = chopin_pwrap_map();
    if (!pwrap_va) return -1;
    int irq = pwrap_spin_lock();
    int rc = chopin_pwrap_probe_locked(pwrap_va);
    if (rc == 0) rc = pmif_spi_read16_locked(pwrap_va, chopin_swinf_off, addr, out);
    pwrap_spin_unlock(irq);
    return rc;
}

int yukino_pwrap_write16(lk_u32 addr, lk_u16 val)
{
    if (addr > 0xFFFFU) return -1;
    lk_uptr pwrap_va = chopin_pwrap_map();
    if (!pwrap_va) return -1;
    int irq = pwrap_spin_lock();
    int rc = chopin_pwrap_probe_locked(pwrap_va);
    if (rc == 0) rc = pmif_spi_write16_locked(pwrap_va, chopin_swinf_off, addr, val);
    pwrap_spin_unlock(irq);
    return rc;
}

/* MT6359P PMIC RTC (base 0x0588, TC_SEC=0x0592..TC_YEA=0x059E, WRTGR=0x05C2,
 * RTC_MIN_YEAR=1968, Android UTC convention). */
#define MT6359_RTC_BBPU       0x0588U
#define MT6359_RTC_BBPU_CBUSY 0x0040U
#define MT6359_RTC_WRTGR      0x05C2U
static long long chopin_rtc_civil_to_utc(int year, int mon, int mday, int hour, int min, int sec)
{
    if (year < 1970 || year > 2095 || mon < 1 || mon > 12) return -1;
    int md[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    int maxd = (mon == 2 && leap) ? 29 : md[mon - 1];
    if (mday < 1 || mday > maxd || hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 59)
        return -1;
    long long y = (long long)year - (mon <= 2 ? 1 : 0);
    long long era = (y >= 0 ? y : y - 399) / 400;
    long long yoe = y - era * 400;
    long long doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + mday - 1;
    long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = era * 146097 + doe - 719468;
    return days * 86400LL + (long long)hour * 3600LL + (long long)min * 60LL + (long long)sec;
}

int chopin_rtc_read_utc(long long *utc_out, int raw_out[6])
{
    if (!utc_out) return -1;
    lk_u16 s1 = 0, mi = 0, ho = 0, dm = 0, mo = 0, ye = 0, s2 = 0;
    int stable = 0, spi_ok = 0;
    for (int tries = 0; tries < 5; ++tries) {
        if (yukino_pwrap_read16(0x0592U, &s1) ||
            yukino_pwrap_read16(0x0594U, &mi) ||
            yukino_pwrap_read16(0x0596U, &ho) ||
            yukino_pwrap_read16(0x0598U, &dm) ||
            yukino_pwrap_read16(0x059CU, &mo) ||
            yukino_pwrap_read16(0x059EU, &ye) ||
            yukino_pwrap_read16(0x0592U, &s2))
            continue;
        spi_ok = 1;
        if ((s2 & 0x3FU) >= (s1 & 0x3FU)) { stable = 1; break; }
    }
    if (!spi_ok) return -1;
    if (!stable) return -2;
    int y = (int)(ye & 0x7FU) + 1968;
    int m = (int)(mo & 0x0FU);
    int d = (int)(dm & 0x1FU);
    int h = (int)(ho & 0x1FU);
    int n = (int)(mi & 0x3FU);
    int s = (int)(s1 & 0x3FU);
    if (raw_out) {
        raw_out[0] = y; raw_out[1] = m; raw_out[2] = d;
        raw_out[3] = h; raw_out[4] = n; raw_out[5] = s;
    }
    long long utc = chopin_rtc_civil_to_utc(y, m, d, h, n, s);
    if (utc <= 0) return -3;
    *utc_out = utc;
    return 0;
}

static int chopin_rtc_utc_to_civil(long long utc, int out[7])
{
    if (utc < 0) return -1;
    long long days = utc / 86400LL;
    long long rem = utc % 86400LL;
    int hour = (int)(rem / 3600LL);
    int min  = (int)((rem % 3600LL) / 60LL);
    int sec  = (int)(rem % 60LL);
    int dow  = (int)((days + 4LL) % 7LL) + 1;
    long long z = days + 719468LL;
    long long era = (z >= 0 ? z : z - 146096LL) / 146097LL;
    long long doe = z - era * 146097LL;
    long long yoe = (doe - doe / 1460LL + doe / 36524LL - doe / 146096LL) / 365LL;
    long long y = yoe + era * 400LL;
    long long doy = doe - (365LL * yoe + yoe / 4LL - yoe / 100LL);
    long long mp = (5LL * doy + 2LL) / 153LL;
    int mday = (int)(doy - (153LL * mp + 2LL) / 5LL + 1LL);
    int mon  = (int)(mp + (mp < 10LL ? 3LL : -9LL));
    int year = (int)(y + (mon <= 2 ? 1LL : 0LL));
    if (year < 1970 || year > 2095) return -1;
    out[0] = year; out[1] = mon; out[2] = mday;
    out[3] = hour; out[4] = min; out[5] = sec;
    out[6] = dow;
    return 0;
}

static int chopin_rtc_wait_ready(void)
{
    lk_u16 bbpu = 0;
    for (int i = 0; i < 500; ++i) {
        if (yukino_pwrap_read16(MT6359_RTC_BBPU, &bbpu) != 0)
            return -1;
        if ((bbpu & MT6359_RTC_BBPU_CBUSY) == 0U)
            return 0;
        IOSleep(1);
    }
    return -2;
}

int chopin_rtc_write_utc(long long utc, int raw_out[6])
{
    int d[7] = {0};
    if (chopin_rtc_utc_to_civil(utc, d) != 0) return -3;
    if (raw_out) {
        for (int i = 0; i < 6; ++i) raw_out[i] = d[i];
    }
    int rc = chopin_rtc_wait_ready();
    if (rc != 0) return rc;
    if (yukino_pwrap_write16(0x0592U, (lk_u16)(d[5] & 0x3FU)) ||
        yukino_pwrap_write16(0x0594U, (lk_u16)(d[4] & 0x3FU)) ||
        yukino_pwrap_write16(0x0596U, (lk_u16)(d[3] & 0x1FU)) ||
        yukino_pwrap_write16(0x0598U, (lk_u16)(d[2] & 0x1FU)) ||
        yukino_pwrap_write16(0x059AU, (lk_u16)(d[6] & 0x07U)) ||
        yukino_pwrap_write16(0x059CU, (lk_u16)(d[1] & 0x0FU)) ||
        yukino_pwrap_write16(0x059EU, (lk_u16)((d[0] - 1968) & 0x7FU)))
        return -4;
    if (yukino_pwrap_write16(MT6359_RTC_WRTGR, 1U) != 0)
        return -5;
    rc = chopin_rtc_wait_ready();
    if (rc != 0) return rc - 10;
    return 0;
}

int yukino_buttons_open(void)
{
    lk_uptr kp = __atomic_load_n(&chopin_kp_va, __ATOMIC_ACQUIRE);
    if (!kp) {
        lk_uptr mapped = (lk_uptr)ml_io_map(CHOPIN_KP_PHYS, 4096UL);
        lk_uptr expected = 0;
        if (mapped) {
            (void)__atomic_compare_exchange_n(&chopin_kp_va, &expected, mapped,
                0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
        }
        kp = __atomic_load_n(&chopin_kp_va, __ATOMIC_ACQUIRE);
    }
    lk_uptr pwrap_va = chopin_pwrap_map();
    int irq = pwrap_spin_lock();
    (void)chopin_pwrap_probe_locked(pwrap_va);
    int pmic_ok = chopin_pmic_ok;
    lk_u32 swinf = chopin_swinf_off;
    lk_u16 hwcid = chopin_hwcid, top = chopin_top_init;
    pwrap_spin_unlock(irq);
    printf("YukinoXNU: chopin buttons kp=%d pmic=%d ch=0x%x hwcid=0x%04x top=0x%04x\n",
           kp != 0, pmic_ok, swinf, (unsigned)hwcid, (unsigned)top);
    return (kp || pmic_ok) ? 1 : -1;
}

int yukino_buttons_sample(unsigned *pressed)
{
    unsigned r = 0;
    if (!pressed) return -1;
    lk_uptr kp = __atomic_load_n(&chopin_kp_va, __ATOMIC_ACQUIRE);
    int pmic_ok = __atomic_load_n(&chopin_pmic_ok, __ATOMIC_ACQUIRE);
    if (!kp && !pmic_ok) return -1;
    if (kp) {
        volatile lk_u16 *b = (volatile lk_u16 *)kp;
        lk_u16 m1 = b[0x04U / 2U];
        (void)b[0x08U / 2U]; (void)b[0x0CU / 2U]; (void)b[0x10U / 2U]; (void)b[0x14U / 2U];
        if (!(m1 & 1U)) r |= 2U;
        if (!(m1 & 2U)) r |= 4U;
    }
    if (pmic_ok) {
        static lk_u64 last_pmic_us;
        static unsigned last_pmic_bits;
        lk_u64 now_us = nvt_time_us();
        if (!last_pmic_us || (now_us - last_pmic_us) >= 25000ULL) {
            lk_u16 top = 0;
            lk_uptr pwrap_va = __atomic_load_n(&chopin_pwrap_va, __ATOMIC_ACQUIRE);
            int irq = pwrap_spin_lock();
            int rc = pmif_spi_read16_locked(pwrap_va, chopin_swinf_off, MT6359_TOPSTATUS_ADDR, &top);
            lk_u16 p_idle = chopin_pwr_idle, h_idle = chopin_home_idle;
            pwrap_spin_unlock(irq);
            if (!rc) {
                unsigned pb = 0;
                if ((top & 2U) != p_idle)
                    pb |= 1U;
                if ((top & 8U) != h_idle)
                    pb |= 4U;
                last_pmic_bits = pb;
            }
            last_pmic_us = now_us;
        }
        r |= last_pmic_bits;
    }
    *pressed = r;
    return 0;
}


void yukino_buttons_diag(char *buf, size_t cap)
{
    if (!buf || !cap) return;
    lk_uptr kp = __atomic_load_n(&chopin_kp_va, __ATOMIC_ACQUIRE);
    lk_u16 m1 = 0xffffU, sel = 0xffffU;
    if (kp) {
        volatile lk_u16 *b = (volatile lk_u16 *)kp;
        m1 = b[0x04U / 2U];
        sel = b[0x20U / 2U];
    }
    int pmic_ok = __atomic_load_n(&chopin_pmic_ok, __ATOMIC_ACQUIRE);
    snprintf(buf, cap, "kp=%d pm=%d hw=%04x m1=%04x sel=%04x top=%04x",
             kp != 0, pmic_ok, (unsigned)chopin_hwcid, (unsigned)m1,
             (unsigned)sel, (unsigned)chopin_top_init);
}

#if defined(__clang__)
#pragma clang attribute pop
#endif

/* ---------- Novatek NT36672C GPIO Bit-Bang SPI + initrd fw download ---------- */
#define CHOPIN_TOUCH_W      1080U
#define CHOPIN_TOUCH_H      2400U
#define CHOPIN_TOUCH_IRQ    19U
#define PIN_CLK             168U
#define PIN_CS              169U
#define PIN_MISO            170U
#define PIN_MOSI            171U
#define NVT_EVENT_BUF       0x22D00U
#define NVT_SWRST_N8_ADDR   0x3F0FEU
#define NVT_RD_FAST_ADDR    0x3F310U

static struct {
    lk_uptr gpio, iocfg_rt, iocfg_tm;
    lk_u64 poll_time, half_ticks;
    lk_u32 prev_mask, fwlen;
    unsigned ff_streak, err_streak, recover_cnt, hw_crc;
    unsigned char *fw;
    volatile int ready, recover_req;
    volatile unsigned bad_reason;
    volatile unsigned char bad_b0, bad_b1;
} nvt;

static struct lk_touch_diagnostics nvt_diag;

static void gpio_set_mode(unsigned pin, unsigned func)
{
    lk_u32 off = 0x300U + (pin / 8U) * 16U;
    unsigned shift = (pin % 8U) * 4U;
    wr32(nvt.gpio + off + 8U, 15U << shift);
    if (func) wr32(nvt.gpio + off + 4U, (func & 15U) << shift);
}

static void pin_dir_out(unsigned pin) { wr32(nvt.gpio + 0x004U + (pin / 32U) * 0x10U, 1U << (pin % 32U)); }
static void pin_dir_in(unsigned pin)  { wr32(nvt.gpio + 0x008U + (pin / 32U) * 0x10U, 1U << (pin % 32U)); }
static void pin_out(unsigned pin, int high)
{
    wr32(nvt.gpio + (high ? 0x104U : 0x108U) + (pin / 32U) * 0x10U, 1U << (pin % 32U));
}
static int pin_in(unsigned pin)
{
    return (rd32(nvt.gpio + 0x200U + (pin / 32U) * 0x10U) & (1U << (pin % 32U))) != 0U;
}
static void pin_settle(void)
{
    lk_u64 ticks = nvt.half_ticks ? nvt.half_ticks : 5ULL, t0, t1;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t0));
    do { __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t1)); } while ((t1 - t0) < ticks);
}

static void nvt_spi_xfer(const unsigned char *tx, unsigned char *rx, unsigned length)
{
    int irq = (length <= 72U) ? ml_set_interrupts_enabled(0) : -1;
    pin_out(PIN_CLK, 0); pin_out(PIN_CS, 0); pin_settle();
    for (unsigned at = 0; at < length; ++at) {
        unsigned char out = tx ? tx[at] : 0xffU, in = 0;
        for (int bit = 7; bit >= 0; --bit) {
            pin_out(PIN_MOSI, (out >> bit) & 1); pin_settle();
            pin_out(PIN_CLK, 1); pin_settle();
            in = (unsigned char)((in << 1) | (pin_in(PIN_MISO) ? 1 : 0));
            pin_out(PIN_CLK, 0); pin_settle();
        }
        if (rx) rx[at] = in;
    }
    pin_out(PIN_CS, 1); __asm__ volatile("dsb sy" ::: "memory"); pin_settle();
    if (irq >= 0) (void)ml_set_interrupts_enabled(irq);
}

static int nvt_write(const unsigned char *buf, lk_u32 len)
{
    static unsigned char tx[4097];
    if (!buf || !len || len > sizeof(tx)) return -1;
    memcpy(tx, buf, len);
    tx[0] |= 0x80U;
    nvt_spi_xfer(tx, NULL, len);
    return 0;
}

static int nvt_read_cmd(unsigned char cmd, unsigned char *out, unsigned len)
{
    unsigned char tx[100] = {0}, rx[100] = {0};
    if (!out || len < 2U || len > 90U) return -1;
    tx[0] = cmd & 0x7FU;
    nvt_spi_xfer(tx, rx, len + 1U);
    for (unsigned i = 1U; i < len; ++i) out[i] = rx[i + 1U];
    out[0] = cmd;
    return 0;
}

static int nvt_set_page(lk_u32 addr)
{
    unsigned char pg[3] = {0xFFU, (unsigned char)((addr >> 15) & 0xFFU), (unsigned char)((addr >> 7) & 0xFFU)};
    return nvt_write(pg, 3U);
}

static int nvt_write_addr(lk_u32 addr, unsigned char v)
{
    unsigned char b[2] = {(unsigned char)(addr & 0x7FU), v};
    if (nvt_set_page(addr)) return -1;
    return nvt_write(b, 2U);
}

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
static lk_u32 fw_le32(const unsigned char *p)
{
    return (lk_u32)p[0] | ((lk_u32)p[1] << 8) | ((lk_u32)p[2] << 16) | ((lk_u32)p[3] << 24);
}

static int nvt_fw_write_block(lk_u32 addr, const unsigned char *data, lk_u32 size)
{
    static unsigned char chunk[4097];
    while (size && (addr & 0x7FU)) {
        lk_u32 room = 0x80U - (addr & 0x7FU);
        lk_u32 len = size < room ? size : room;
        if (len > 31U) len = 31U;
        if (nvt_set_page(addr)) return -1;
        chunk[0] = (unsigned char)((addr & 0x7FU) | 0x80U);
        memcpy(chunk + 1, data, len);
        nvt_spi_xfer(chunk, NULL, len + 1U);
        addr += len; data += len; size -= len;
    }
    lk_u32 sent = 0U;
    while (size >= 4096U) {
        if (nvt_set_page(addr)) return -1;
        chunk[0] = (unsigned char)((addr & 0x7FU) | 0x80U);
        memcpy(chunk + 1, data, 4096U);
        nvt_spi_xfer(chunk, NULL, 4097U);
        addr += 4096U; data += 4096U; size -= 4096U;
        sent += 4096U;
        if ((sent & 0x3FFFU) == 0U) IOSleep(1U);
    }
    while (size) {
        lk_u32 room = 0x80U - (addr & 0x7FU);
        lk_u32 len = size < room ? size : room;
        if (len > 31U) len = 31U;
        if (nvt_set_page(addr)) return -1;
        chunk[0] = (unsigned char)((addr & 0x7FU) | 0x80U);
        memcpy(chunk + 1, data, len);
        nvt_spi_xfer(chunk, NULL, len + 1U);
        addr += len; data += len; size -= len;
    }
    return 0;
}

static int nvt_fw_crc_bank(lk_u32 desc, lk_u32 sram, lk_u32 length_reg,
                           lk_u32 size, lk_u32 golden, lk_u32 crc, unsigned len_bytes)
{
    unsigned char b[8] = {0};
    if (nvt_set_page(desc)) return -1;
    b[0] = (unsigned char)(desc & 0x7FU);
    b[1] = (unsigned char)sram;
    b[2] = (unsigned char)(sram >> 8);
    b[3] = (unsigned char)(sram >> 16);
    if (nvt_write(b, 4U)) return -1;

    b[0] = (unsigned char)(length_reg & 0x7FU);
    b[1] = (unsigned char)size;
    b[2] = (unsigned char)(size >> 8);
    b[3] = (unsigned char)((size >> 16) & 1U);
    if (nvt_write(b, len_bytes)) return -1;

    b[0] = (unsigned char)(golden & 0x7FU);
    b[1] = (unsigned char)crc;
    b[2] = (unsigned char)(crc >> 8);
    b[3] = (unsigned char)(crc >> 16);
    b[4] = (unsigned char)(crc >> 24);
    return nvt_write(b, 5U);
}

static int nvt_fw_download(const unsigned char *fw, lk_u32 fwlen, unsigned hw_crc,
                           void (*delay_ms)(unsigned), unsigned char *out_st)
{
    if (!fw || fwlen < 0x30U) return -1;
    lk_u32 header_end = fw_le32(fw);
    if (header_end < 0x30U || header_end > fwlen) return -2;
    lk_u32 info_count = (header_end - 0x30U) / 0x10U;
    lk_u32 ovly_count = (fw[0x28] & 0x10U) ? (fw[0x28] & 0x0FU) : 0U;
    if (2U + info_count + ovly_count > 32U) return -3;

    lk_u32 bin0 = fw_le32(fw + 0x00), sram0 = fw_le32(fw + 0x04), size0 = fw_le32(fw + 0x08);
    lk_u32 bin1 = fw_le32(fw + 0x0C), sram1 = fw_le32(fw + 0x10), size1 = fw_le32(fw + 0x14);

    /* Bootloader reset (SPI only, no reset-gpio) */
    (void)nvt_write_addr(NVT_SWRST_N8_ADDR, 0x69U);
    delay_ms(5);
    (void)nvt_write_addr(NVT_RD_FAST_ADDR, 0x00U);

    if (size0 && nvt_fw_write_block(sram0, fw + bin0, size0 + 1U)) return -4;
    if (size1 && nvt_fw_write_block(sram1, fw + bin1, size1 + 1U)) return -4;

    for (lk_u32 i = 0; i < info_count; ++i) {
        lk_u32 pos = 0x30U + i * 0x10U;
        lk_u32 sr = fw_le32(fw + pos), sz = fw_le32(fw + pos + 4U), bn = fw_le32(fw + pos + 8U);
        if (sz && (bn + sz + 1U <= fwlen) && nvt_fw_write_block(sr, fw + bn, sz + 1U)) return -4;
    }
    for (lk_u32 i = 0; i < ovly_count; ++i) {
        lk_u32 pos = bin1 + i * 0x10U;
        lk_u32 sr = fw_le32(fw + pos), sz = fw_le32(fw + pos + 4U), bn = fw_le32(fw + pos + 8U);
        if (sz && (bn + sz + 1U <= fwlen) && nvt_fw_write_block(sr, fw + bn, sz + 1U)) return -4;
    }

    if (hw_crc) {
        unsigned len_bytes = (hw_crc == 1U) ? 3U : 4U;
        if (nvt_fw_crc_bank(0x3F128U, sram0, 0x3F118U, size0, 0x3F100U, fw_le32(fw + 0x18), len_bytes)) return -5;
        if (nvt_fw_crc_bank(0x3F12CU, sram1, 0x3F130U, size1, 0x3F104U, fw_le32(fw + 0x1C), len_bytes)) return -6;

        unsigned char b[2] = {0};
        if (!nvt_set_page(0x3F30EU) && !nvt_read_cmd(0x0EU, b, 2U)) {
            b[0] = 0x0EU;
            b[1] |= 0x80U;
            (void)nvt_write(b, 2U);
        }
    }

    (void)nvt_write_addr(NVT_EVENT_BUF | 0x60U, 0x00U);
    (void)nvt_write_addr(NVT_EVENT_BUF | 0x50U, 0xAEU);
    if (nvt_write_addr(0x3F10DU, 0x01U)) return -7;
    delay_ms(5);

    (void)nvt_set_page(NVT_EVENT_BUF | 0x60U);
    for (int r = 0; r < 50; ++r) {
        unsigned char st[6] = {0};
        if (!nvt_read_cmd(0x60U, st, 6U)) {
            *out_st = st[1];
            if (st[1] >= 0xA0U && st[1] <= 0xAFU) {
                (void)nvt_set_page(NVT_EVENT_BUF);
                return 0;
            }
        }
        delay_ms(10);
    }
    return -8;
}

extern volatile int g_yukino_disp_rec_done;
extern int yukino_display_is_off(void);

static void nvt_gpio_init(void)
{
    for (unsigned p = 168U; p <= 171U; ++p) gpio_set_mode(p, 0U);
    pin_out(PIN_CS, 1); pin_out(PIN_CLK, 0); pin_out(PIN_MOSI, 0);
    pin_dir_out(PIN_CLK); pin_dir_out(PIN_CS); pin_dir_out(PIN_MOSI); pin_dir_in(PIN_MISO);
    wr32(nvt.iocfg_rt + 0x34U, 1U << 8);
    gpio_set_mode(CHOPIN_TOUCH_IRQ, 0U); pin_dir_in(CHOPIN_TOUCH_IRQ);
    wr32(nvt.iocfg_tm + 0x54U, 1U << 11);
}

static int nvt_reload_fw(unsigned reason, unsigned b0, unsigned b1)
{
    if (!nvt.fw || nvt.fwlen < 0x30U) return -10;
    __atomic_store_n(&nvt.ready, 0, __ATOMIC_RELEASE);
    IOSleep(20U);
    nvt_gpio_init();
    unsigned char fw_st = 0; int rc = -99;
    for (int tries = 0; tries < 3; ++tries) {
        rc = nvt_fw_download(nvt.fw, nvt.fwlen, nvt.hw_crc, IOSleep, &fw_st);
        if (rc == 0) break;
        IOSleep(100U);
    }
    ++nvt.recover_cnt; nvt.err_streak = 0U; nvt.ff_streak = 0U;
    __atomic_store_n(&nvt.recover_req, 0, __ATOMIC_RELEASE);
    printf("YukinoXNU NVT: recover reason=%u b=%02x,%02x rc=%d st=0x%02x cnt=%u\n",
           reason, b0, b1, rc, (unsigned)fw_st, nvt.recover_cnt);
    int ok = (rc == 0);
    __atomic_store_n(&nvt.ready, ok, __ATOMIC_RELEASE);
    __atomic_store_n(&nvt_diag.ready, ok, __ATOMIC_RELAXED);
    return rc;
}

static void nvt_fw_thread(void *param, int wait_result)
{
    (void)param; (void)wait_result;
    lk_u64 frq = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frq));
    nvt.half_ticks = (frq >= 10000000ULL) ? (frq / 2500000ULL) : 5ULL;

    IOSleep(18000U);
    while (!__atomic_load_n(&g_yukino_disp_rec_done, __ATOMIC_ACQUIRE)) IOSleep(100U);
    nvt_gpio_init();

    unsigned char id[8] = {0}, fw_st = 0;
    int rc_id = -1, rc_fw = -99;
    if (!nvt_set_page(0x3F004U)) rc_id = nvt_read_cmd(0x04U, id, 7U);

    if (!rc_id && id[4] == 0x72U && id[5] == 0x66U && id[6] == 0x03U && chopin_fw_phys && chopin_fw_size >= 0x40ULL) {
        const volatile unsigned char *vrd = (const volatile unsigned char *)ml_io_map((unsigned long)chopin_fw_phys, (unsigned long)chopin_fw_size);
        unsigned char *rd_ram = vrd ? (unsigned char *)IOMalloc((size_t)chopin_fw_size) : NULL;
        if (vrd && rd_ram) {
            for (lk_u64 i = 0; i < chopin_fw_size; ++i) rd_ram[i] = vrd[i];
            const unsigned char *fw = NULL; lk_u32 fwlen = 0;
            for (lk_u64 off = 0; off + 12ULL <= chopin_fw_size; ++off) {
                if (memcmp(rd_ram + off, "NVTFW001", 8) == 0) {
                    fwlen = fw_le32(rd_ram + off + 8ULL);
                    if (off + 12ULL + fwlen <= chopin_fw_size) fw = rd_ram + off + 12ULL;
                    break;
                }
            }
            if (fw && fwlen >= 0x30U) {
                unsigned hw_crc = (id[1] == 0x0CU || id[1] == 0x0DU || id[1] == 0x0EU || id[1] == 0x20U) ? 2U :
                                  ((id[1] == 0x0AU || id[1] == 0x0BU) ? 1U : 0U);
                unsigned char *fw_keep = (unsigned char *)IOMalloc((size_t)fwlen);
                if (fw_keep) { memcpy(fw_keep, fw, (size_t)fwlen); nvt.fw = fw_keep; nvt.fwlen = fwlen; nvt.hw_crc = hw_crc; }
                rc_fw = nvt_fw_download(fw, fwlen, hw_crc, IOSleep, &fw_st);
            }
            IOFree(rd_ram, (size_t)chopin_fw_size);
        }
    }

    printf("YukinoXNU NVT: boot fw rc=%d st=0x%02x keep=%u\n", rc_fw, (unsigned)fw_st, (unsigned)nvt.fwlen);
    yukino_ui_power(rc_fw == 0 ? "NVT ok" : "NVT err", chopin_pmic_ok ? "PWR ok" : "PWR err");
    int ok = (rc_fw == 0);
    __atomic_store_n(&nvt.ready, ok, __ATOMIC_RELEASE);
    __atomic_store_n(&nvt_diag.ready, ok, __ATOMIC_RELAXED);
    if (!nvt.fw) return;

    int prev_off = yukino_display_is_off();
    unsigned idle_ticks = 0U;
    for (;;) {
        IOSleep(250U);
        int off = yukino_display_is_off();
        if (off) { prev_off = 1; idle_ticks = 0U; continue; }
        int need_check = 0; unsigned reason = 0U;
        if (prev_off) { prev_off = 0; IOSleep(60U); need_check = 1; reason = 4U; }
        if (__atomic_load_n(&nvt.recover_req, __ATOMIC_ACQUIRE)) {
            (void)nvt_reload_fw(nvt.bad_reason, nvt.bad_b0, nvt.bad_b1);
            idle_ticks = 0U; continue;
        }
        if (!need_check && ++idle_ticks >= 20U && !nvt.prev_mask) { idle_ticks = 0U; need_check = 1; reason = 5U; }
        if (need_check) {
            __atomic_store_n(&nvt.ready, 0, __ATOMIC_RELEASE);
            IOSleep(16U);
            unsigned char st[6] = {0};
            int r = (nvt_set_page(NVT_EVENT_BUF | 0x60U) == 0 && nvt_read_cmd(0x60U, st, 6U) == 0) ? 0 : -1;
            if (r != 0 || st[1] < 0xA0U || st[1] > 0xAFU) (void)nvt_reload_fw(reason, st[1], st[2]);
            else { (void)nvt_set_page(NVT_EVENT_BUF); __atomic_store_n(&nvt.ready, 1, __ATOMIC_RELEASE); }
        }
    }
}


int yukino_touch_open(void (*delay_ms)(unsigned))
{
    if (!delay_ms) return -1;
    nvt.gpio     = (lk_uptr)ml_io_map(0x10005000UL, 4096UL);
    nvt.iocfg_rt = (lk_uptr)ml_io_map(0x11EA0000UL, 4096UL);
    nvt.iocfg_tm = (lk_uptr)ml_io_map(0x11F30000UL, 4096UL);
    if (!nvt.gpio || !nvt.iocfg_rt || !nvt.iocfg_tm) return -1;

    yukino_ui_power("PEARL5.19 waiting 18s...", "1125x2436@458 + viewport");
    void *th = NULL;
    if (kernel_thread_start(nvt_fw_thread, NULL, &th) == 0 && th)
        thread_deallocate(th);
    return 1;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
__attribute__((minsize))
int yukino_touch_poll(struct lk_touch_frame *frame)
{
    if (!frame || !nvt.ready) return 0;
    lk_u64 now = nvt_time_us();
    if (pin_in(CHOPIN_TOUCH_IRQ) && !nvt.prev_mask && (now - nvt.poll_time) < 8000ULL) return 0;
    nvt.poll_time = now;

    unsigned char pt[68] = {0};
    if (nvt_set_page(NVT_EVENT_BUF) || nvt_read_cmd(0x00U, pt, 66U)) return -1;

    unsigned char csum = 0U, esd = 1U, wdt = 1U, all_ff = 1U;
    for (int i = 1; i <= 65; ++i) {
        unsigned char b = pt[i];
        csum = (unsigned char)(csum + b);
        if (b != 0xFFU) all_ff = 0U;
        if (i <= 6) {
            if (b != 0x77U) esd = 0U;
            if (b != 0xFDU && b != 0xFEU) wdt = 0U;
        }
    }
    if (esd) return 0;
    if (wdt) {
        nvt.bad_reason = 2U; nvt.bad_b0 = pt[1]; nvt.bad_b1 = pt[2];
        __atomic_store_n(&nvt.ready, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&nvt.recover_req, 1, __ATOMIC_RELEASE);
        if (nvt.prev_mask) { memset(frame, 0, sizeof(*frame)); nvt.prev_mask = 0U; return 1; }
        return 0;
    }
    if (all_ff) {
        if (!nvt.prev_mask || ++nvt.ff_streak < 2U) return 0;
        memset(frame, 0, sizeof(*frame)); nvt.prev_mask = 0U; return 1;
    }
    nvt.ff_streak = 0U;
    if (csum) {
        if (++nvt.err_streak >= 16U) {
            nvt.bad_reason = 3U; nvt.bad_b0 = pt[1]; nvt.bad_b1 = pt[2];
            __atomic_store_n(&nvt.ready, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&nvt.recover_req, 1, __ATOMIC_RELEASE);
        }
        return 0;
    }
    nvt.err_streak = 0U;

    memset(frame, 0, sizeof(*frame));
    for (int i = 0; i < LK_TOUCH_CONTACTS; ++i) {
        int pos = 1 + 6 * i;
        unsigned id = (unsigned)(pt[pos] >> 3);
        unsigned st = (unsigned)(pt[pos] & 7U);
        if (id < 1U || id > LK_TOUCH_CONTACTS || (st != 1U && st != 2U)) continue;
        lk_u32 x = ((lk_u32)pt[pos + 1] << 4) | ((lk_u32)pt[pos + 3] >> 4);
        lk_u32 y = ((lk_u32)pt[pos + 2] << 4) | ((lk_u32)pt[pos + 3] & 0x0FU);
        if (x < CHOPIN_TOUCH_W && y < CHOPIN_TOUCH_H) {
            unsigned slot = id - 1U;
            frame->mask |= (1U << slot);
            frame->x[slot] = (lk_u16)x;
            frame->y[slot] = (lk_u16)y;
        }
    }

    if (frame->mask == 0U && nvt.prev_mask == 0U) return 0;
    nvt.prev_mask = frame->mask;
    return 1;
}

void yukino_touch_bounds(lk_u32 *w, lk_u32 *h) { if (w) *w = CHOPIN_TOUCH_W; if (h) *h = CHOPIN_TOUCH_H; }
void yukino_touch_diagnostics(struct lk_touch_diagnostics *d) { if (d) *d = nvt_diag; }

#if defined(__clang__)
#pragma clang attribute pop
#endif
