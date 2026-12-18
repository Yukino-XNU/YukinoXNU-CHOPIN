/* SPDX-License-Identifier: GPL-2.0-only
 * MT6893 AP I2C V2 short PIO transfers (chopin-kernel i2c-mtk.h V2_OFFSET_*).
 */
#include <lk/xnu_power.h>
#include <IOKit/IOLocks.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

extern unsigned long ml_io_map(unsigned long, unsigned long);

static struct native_bus {
    lk_uptr registers;
    IOLock *lock;
    int failed;
    lk_u16 init_timing, last_stat;
    lk_u32 infra_sta, leaf_sta;
    unsigned err_cnt;
} buses[4];

static lk_uptr gpio_base, infracfg_base;

static lk_u64 usec(void)
{
    lk_u64 t, h;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(h));
    return h ? (t / h) * 1000000ULL + (t % h) * 1000000ULL / h : 0ULL;
}

static inline lk_u16 rd16(const struct native_bus *b, unsigned off)
{
    lk_u16 v = *(volatile lk_u16 *)(b->registers + off);
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}

static inline void wr16(struct native_bus *b, unsigned off, lk_u16 v)
{
    __asm__ volatile("dmb oshst" ::: "memory");
    *(volatile lk_u16 *)(b->registers + off) = v;
    __asm__ volatile("dsb osh" ::: "memory");
}

static void set_pin_mode(unsigned pin, unsigned function)
{
    volatile lk_u32 *reg = (volatile lk_u32 *)(gpio_base + 0x300U + (pin / 8U) * 16U);
    unsigned shift = (pin % 8U) * 4U;
    *reg = (*reg & ~(0xfU << shift)) | ((function & 0x7U) << shift);
    __asm__ volatile("dsb osh" ::: "memory");
}

static inline lk_u16 fifo_clr_val(const struct native_bus *b)
{
    /* Multichannel controllers (i2c9 ch_offset +0x100) require I2C_FIFO_ADDR_CLR_MCH (bit 2). */
    return (b->registers & 0xfffU) ? 5U : 1U;
}

static void init_bus_timing(struct native_bus *b, lk_u64 base)
{
    static const lk_u16 seq[][2] = {
        {0x48U, 0x0404U}, {0x30U, 0x0000U}, {0x28U, 0x8001U},
        {0x1cU, 0x000aU}, {0x2cU, 0x00a9U}, {0x20U, 0x0229U}
    };
    wr16(b, 0x08U, 0U);
    wr16(b, 0x0cU, 0x1ffU);
    wr16(b, 0x38U, fifo_clr_val(b));
    wr16(b, 0x34U, (base == 0x11f00000ULL) ? 0x0000U : 0x0003U);
    for (unsigned i = 0; i < 6U; ++i)
        wr16(b, seq[i][0], seq[i][1]);
}

static int pio_transfer(struct native_bus *b, unsigned address,
                        const unsigned char *tx, unsigned nt,
                        unsigned char *rx, unsigned nr)
{
    if (!b || b->failed || address < 8U || address > 0x77U ||
        (!nt && !nr) || nt > 8U || nr > 8U || (nt && !tx) || (nr && !rx))
        return -1;
    if ((rd16(b, 0x24U) & 1U) || !rd16(b, 0x20U))
        return -1;

    lk_u16 mask = rd16(b, 0x08U);
    lk_u16 control = rd16(b, 0x10U);
    lk_u16 hs = rd16(b, 0x30U);

    wr16(b, 0x08U, 0U);
    wr16(b, 0x0cU, 0x1ffU);
    wr16(b, 0x38U, fifo_clr_val(b));

    control = (lk_u16)((control & ~0x0356U) | 0x0020U | (!(hs & 0x80U) ? 0x0008U : 0U) | (nt && nr ? 0x0012U : 0U));
    wr16(b, 0x10U, control);
    wr16(b, 0x04U, (lk_u16)((address << 1) | (!nt ? 1U : 0U)));
    wr16(b, 0x14U, (lk_u16)(nt ? nt : nr));
    wr16(b, 0x44U, (lk_u16)(nt && nr ? nr : 0U));
    wr16(b, 0x18U, (lk_u16)(nt && nr ? 2U : 1U));

    for (unsigned i = 0; i < nt; ++i)
        wr16(b, 0x00U, (lk_u16)tx[i]);

    wr16(b, 0x40U, 1U);
    wr16(b, 0x24U, 1U);

    lk_u64 start = usec();
    unsigned spins = 0;
    lk_u16 status = 0;
    for (;;) {
        status = rd16(b, 0x0cU);
        if (status & 0x012fU)
            break;
        if (++spins == 200000U || (usec() - start) >= 10000ULL) {
            b->failed = 1;
            b->last_stat = status;
            b->err_cnt++;
            wr16(b, 0x08U, mask);
            return -1;
        }
    }

    b->last_stat = status;
    int error = (status & 0x012eU) != 0U || !(status & 0x0001U);
    if (!error && nr) {
        for (unsigned i = 0; i < nr; ++i)
            rx[i] = (unsigned char)(rd16(b, 0x00U) & 0xffU);
    } else if (error) {
        b->err_cnt++;
    }

    wr16(b, 0x0cU, status);
    wr16(b, 0x38U, fifo_clr_val(b));
    wr16(b, 0x08U, mask);
    return error ? -1 : 0;
}

static int transfer_locked(void *context, unsigned address,
                           const unsigned char *tx, unsigned nt,
                           unsigned char *rx, unsigned nr)
{
    struct native_bus *b = (struct native_bus *)context;
    IOLockLock(b->lock);
    int error = pio_transfer(b, address, tx, nt, rx, nr);
    IOLockUnlock(b->lock);
    return error;
}

lk_u32 yukino_mt6893_i2c_pack(unsigned slot)
{
    if (slot >= 4U || !buses[slot].registers)
        return 0U;
    const struct native_bus *b = &buses[slot];
    return ((lk_u32)b->init_timing << 16) | (lk_u32)b->last_stat;
}

int yukino_i2c_open(unsigned slot, lk_u64 base, lk_u64 clock, unsigned gate,
                    unsigned scl, unsigned sda, unsigned function, struct lk_power_bus *out)
{
    if (slot >= 4U || !out || base < 0x11000000ULL || base > 0x11ffffffULL || (base & 4095ULL) ||
        clock < 0x11000000ULL || clock > 0x11ffffffULL || (clock & 4095ULL) || gate > 31U ||
        scl > 219U || sda > 219U || function > 7U)
        return -1;

    struct native_bus *b = &buses[slot];
    if (!b->lock && !(b->lock = IOLockAlloc()))
        return -1;

    if (!infracfg_base)
        infracfg_base = (lk_uptr)ml_io_map(0x10001000UL, 4096UL);
    if (!gpio_base)
        gpio_base = (lk_uptr)ml_io_map(0x10005000UL, 4096UL);
    lk_uptr cg = (lk_uptr)ml_io_map((unsigned long)clock, 4096UL);
    b->registers = (lk_uptr)ml_io_map((unsigned long)base, 4096UL);
    if (!infracfg_base || !gpio_base || !cg || !b->registers)
        return -1;

    __asm__ volatile("dmb oshst" ::: "memory");
    *(volatile lk_u32 *)(infracfg_base + 0x84U) = (1U << 11);
    if (base == 0x11f00000ULL)
        *(volatile lk_u32 *)(infracfg_base + 0xa8U) = (1U << 18);
    else if (base == 0x11f01000ULL)
        *(volatile lk_u32 *)(infracfg_base + 0xc4U) = (1U << 6);
    *(volatile lk_u32 *)(cg + 0xe04U) = (1U << gate);
    __asm__ volatile("dsb osh" ::: "memory");

    if ((*(volatile lk_u32 *)(infracfg_base + 0x90U) & (1U << 11)) ||
        (base == 0x11f01000ULL && (*(volatile lk_u32 *)(infracfg_base + 0xc8U) & (1U << 6))) ||
        (*(volatile lk_u32 *)(cg + 0xe00U) & (1U << gate)))
        return -1;

    /* i2c9@11CB1000 uses AP ch_offset_default = +0x100 unconditionally. */
    if (base == 0x11cb1000ULL)
        b->registers += 0x100U;

    set_pin_mode(scl, function);
    set_pin_mode(sda, function);

    b->init_timing = rd16(b, 0x20U);
    if (!b->init_timing)
        init_bus_timing(b, base);
    int busy = 0;
    for (unsigned attempt = 0; attempt < 2U; ++attempt) {
        busy = 0;
        for (lk_u64 deadline = usec() + 5000ULL; rd16(b, 0x24U) & 1U;) {
            if (usec() >= deadline) {
                busy = 1;
                break;
            }
            __asm__ volatile("yield" ::: "memory");
        }
        if (!busy)
            break;
        if (attempt == 0U) {
            wr16(b, 0x08U, 0U);
            wr16(b, 0x0cU, 0x1ffU);
            wr16(b, 0x38U, fifo_clr_val(b));
            for (lk_u64 settle = usec() + 100ULL; usec() < settle;)
                __asm__ volatile("yield" ::: "memory");
            wr16(b, 0x0cU, 0x1ffU);
            if (!rd16(b, 0x20U))
                init_bus_timing(b, base);
        }
    }
    if (busy || !rd16(b, 0x20U)) {
        b->last_stat = rd16(b, 0x24U);
        return -1;
    }

    b->failed = 0;
    *out = (struct lk_power_bus){ .context = b, .transfer = transfer_locked };
    return 0;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
