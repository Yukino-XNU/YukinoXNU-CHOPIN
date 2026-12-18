#include <lk/gic.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

#define READ(reg) ({ lk_u64 v; __asm__ volatile("mrs %0, " reg : "=r"(v)); v; })
#define WRITE(reg, value) __asm__ volatile("msr " reg ", %0" :: "r"((lk_u64)(value)) : "memory")
static void sync(void) { __asm__ volatile("dsb sy\n\tisb" ::: "memory"); }
static lk_u32 read32(lk_uptr base, lk_u32 offset) { return *(volatile lk_u32 *)(base + offset); }
static void write32(lk_uptr base, lk_u32 offset, lk_u32 v) { *(volatile lk_u32 *)(base + offset) = v; }
static int reader(const volatile lk_u32 *p, lk_u32 *v) { *v = *p; return 0; }
static int wait_clear(lk_uptr base, lk_u32 offset, lk_u32 mask, lk_u64 timeout)
{
    lk_u64 start = READ("cntpct_el0");
    while (read32(base, offset) & mask)
        if (READ("cntpct_el0") - start >= timeout) return -1;
    return 0;
}

int lk_gic_group1_init(struct lk_memory_range d, struct lk_memory_range r, lk_u32 irq, lk_u32 sgi)
{
    if (READ("CurrentEL") != 4 || !(READ("daif") & 0x80) || irq < 16 || irq > 31 || sgi > 15 ||
        !d.base || !r.base || (d.base & 3) || (r.base & 3) || d.size < 0x10000 ||
        r.size < 0x20000 || r.size > 0x10000000 ||
        d.size > ~(lk_u64)0 - d.base || r.size > ~(lk_u64)0 - r.base) return 1;
    lk_u64 frequency = READ("cntfrq_el0");
    if (frequency < 1000 || frequency > 1000000000) return 1;
    lk_u64 timeout = frequency / 10;
    lk_u32 revision = (read32(d.base, 0xffe8) >> 4) & 15;
    if (revision != 3 && revision != 4) return 1;
    lk_u32 ctl = read32(d.base, 0);
    if (wait_clear(d.base, 0, 0x80000000, timeout)) return 2;
    if (!(ctl & 16)) {
        /* Fresh single-state GIC only. NS firmware routing remains intact. */
        if (!(ctl & 64) || (ctl & 3)) return 2;
        write32(d.base, 0, ctl | 16);
        sync();
        if (wait_clear(d.base, 0, 0x80000000, timeout) || !(read32(d.base, 0) & 16)) return 2;
    }
    lk_u64 at;
    if (lk_gicr_lookup((const volatile void *)(lk_uptr)r.base, r.size,
                        READ("mpidr_el1"), reader, &at)) return 3;
    lk_uptr rd = r.base + at;
    lk_u32 waker = read32(rd, 0x14), bit = (1U << irq) | (1U << sgi);
    if ((waker & 2) && !(waker & 4)) return 4;
    write32(rd, 0x14, waker & ~2U);
    sync();
    if (wait_clear(rd, 0x14, 4, timeout) || (read32(rd, 0x10300) & bit)) return 4;
    write32(rd, 0x10180, bit);
    if (wait_clear(rd, 0, 8, timeout)) return 4;
    /* IGROUPR/IGRPMODR are protected in the NS view when DS=0. */
    if (ctl & 64) write32(rd, 0x10080, read32(rd, 0x10080) | bit);
    lk_u32 priority = 0x10400 + (irq / 4) * 4, shift = (irq % 4) * 8;
    lk_u32 sgi_priority = 0x10400 + (sgi / 4) * 4, sgi_shift = (sgi % 4) * 8;
    lk_u32 config = 0x10c00 + (irq / 16) * 4, edge = 2U << ((irq % 16) * 2);
    write32(rd, priority, read32(rd, priority) & ~(255U << shift));
    write32(rd, sgi_priority, read32(rd, sgi_priority) & ~(255U << sgi_shift));
    write32(rd, config, read32(rd, config) & ~edge);
    sync();
    if (((ctl & 64) && (read32(rd, 0x10080) & bit) != bit) ||
        ((read32(rd, priority) >> shift) & 255) ||
        ((read32(rd, sgi_priority) >> sgi_shift) & 255) || (read32(rd, config) & edge)) return 5;
    WRITE("S3_0_C12_C12_5", READ("S3_0_C12_C12_5") | 1); /* ICC_SRE_EL1 */
    sync();
    if (!(READ("S3_0_C12_C12_5") & 1)) return 6;
    WRITE("S3_0_C12_C12_7", 0); /* ICC_IGRPEN1_EL1 */
    WRITE("S3_0_C12_C12_4", READ("S3_0_C12_C12_4") & ~2ULL); /* EOImode=0 */
    WRITE("S3_0_C12_C12_3", 0); /* ICC_BPR1_EL1 */
    WRITE("S3_0_C4_C6_0", 0x10); /* Timer and SGI have priority zero. */
    sync();
    if ((READ("S3_0_C12_C12_4") & 2) || !READ("S3_0_C4_C6_0")) return 6;
    write32(rd, 0x10100, bit);
    write32(d.base, 0, read32(d.base, 0) | 2);
    if (wait_clear(d.base, 0, 0x80000000, timeout)) return 7;
    WRITE("S3_0_C12_C12_7", 1);
    sync();
    if ((read32(rd, 0x10100) & bit) != bit || !(read32(d.base, 0) & 2) ||
        !(READ("S3_0_C12_C12_7") & 1)) return 7;
    return 0;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
