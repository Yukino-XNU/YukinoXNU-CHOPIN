#include <lk/gic.h>
#include <lk/cpu.h>
#include <lk/probe.h>
#include <lk/log.h>

#define READ(reg) ({ lk_u64 v; __asm__ volatile("mrs %0, " reg : "=r"(v)); v; })
#define WRITE(reg, value) __asm__ volatile("msr " reg ", %0" :: "r"((lk_u64)(value)) : "memory")
#define SRE "S3_0_C12_C12_5"
#define PMR "S3_0_C4_C6_0"
#define BPR1 "S3_0_C12_C12_3"
#define CTLR "S3_0_C12_C12_4"
#define IGRPEN1 "S3_0_C12_C12_7"
#define STAGE(value) do { r->stage = (value); lk_debug_event("irq.test.stage", (value)); } while (0)

extern unsigned char lk_gic_test_vectors[] __attribute__((visibility("hidden")));
volatile lk_u64 lk_gic_test_irq_seen __attribute__((visibility("hidden")));

static lk_u32 read32(lk_uptr base, lk_u32 offset)
{
    return *(volatile lk_u32 *)(base + offset);
}
static void write32(lk_uptr base, lk_u32 offset, lk_u32 value)
{
    *(volatile lk_u32 *)(base + offset) = value;
}
static void sync(void) { __asm__ volatile("dsb sy\n\tisb" ::: "memory"); }
static int wait_clear(lk_uptr base, lk_u32 offset, lk_u32 mask, lk_u64 ticks)
{
    lk_u64 start = lk_cpu_ticks();
    while (read32(base, offset) & mask)
        if (lk_cpu_ticks() - start >= ticks) return -1;
    return 0;
}

int lk_gic_timer_test(struct lk_memory_range distributor, struct lk_memory_range redistributors,
                      lk_u32 irq, struct lk_gic_test *r)
{
    if (!r) return -1;
    *r = (struct lk_gic_test){.stage = 1, .intid = ~0U};
    STAGE(1);
    if (READ("CurrentEL") != 4 || !(READ("daif") & 0x80) || (READ("sctlr_el1") & 5)) return -2;
    if (irq < 16 || irq > 31 || !distributor.base || distributor.size < 0x10000 ||
        distributor.base > ~(lk_u64)0 - distributor.size ||
        redistributors.base > ~(lk_u64)0 - redistributors.size ||
        (distributor.base & 0xffff) || (redistributors.base & 0xffff)) return -1;
    r->frequency = lk_cpu_counter_frequency();
    if (r->frequency < 1000 || r->frequency > 1000000000 || !(READ(SRE) & 1)) return -2;
    lk_u64 timeout = r->frequency / 10; /* Every hardware wait is bounded to 100ms. */
    lk_uptr dist = distributor.base;
    lk_u32 id;
    if (lk_probe_read32((const volatile lk_u32 *)(dist + 0xffe8), &id) ||
        ((id >> 4 & 15) != 3 && (id >> 4 & 15) != 4)) return -1;
    lk_u32 dist_ctl = read32(dist, 0);
    r->distributor = dist_ctl;
    /* DS is visible as 1 only in the single-security-state view. With
     * security enabled, NS IGROUPR/IGRPMODR are RAZ/WI (IHI0069H.b
     * 12.11.12/14). Firmware must already assign the PPI to Non-secure. */
    int single_state = !!(dist_ctl & 64);
    /* Never change ARE or reset the distributor inherited from firmware.
     * With ARE=1, Group 1 enable is bit 1 in both the NS and single-state views. */
    if (!(dist_ctl & 16) || (dist_ctl & 0x80000000)) return -2;
    STAGE(2);
    lk_u64 offset;
    if (lk_gicr_find((const volatile void *)(lk_uptr)redistributors.base,
                     redistributors.size, READ("mpidr_el1"), &offset)) return -1;
    lk_uptr rd = redistributors.base + offset;
    r->redistributor = rd;
    STAGE(3);
    lk_u32 bit = 1U << irq;
    lk_u32 old_timer = READ("cntv_ctl_el0");
    /* An active/pending timer belongs to the preceding stage. Do not consume it. */
    if ((old_timer & 1) || (read32(rd, 0x10200) & bit) || (read32(rd, 0x10300) & bit)) return -2;
    lk_u64 old_cval = READ("cntv_cval_el0"), old_vbar = READ("vbar_el1");
    lk_u64 old_pmr = READ(PMR), old_bpr = READ(BPR1), old_ctl = READ(CTLR);
    lk_u64 old_group_enable = READ(IGRPEN1);
    lk_u32 old_waker = read32(rd, 0x14), old_group = read32(rd, 0x10080);
    if ((old_waker & 2) && !(old_waker & 4)) return -2; /* Sleep transition not complete. */
    lk_u32 old_modifier = read32(rd, 0x10d00), old_enable = read32(rd, 0x10100);
    lk_u32 priority_offset = 0x10400 + (irq / 4) * 4, priority_shift = (irq % 4) * 8;
    lk_u32 config_offset = 0x10c00 + (irq / 16) * 4, edge_bit = 2U << ((irq % 16) * 2);
    lk_u32 old_priority = read32(rd, priority_offset), old_config = read32(rd, config_offset);
    int status = -1;
    STAGE(4);
    write32(rd, 0x14, old_waker & ~2U);
    sync();
    if (wait_clear(rd, 0x14, 4, timeout)) goto restore;
    write32(rd, 0x10180, bit);
    if (wait_clear(rd, 0, 8, timeout)) goto restore;
    STAGE(5);
    if (single_state) write32(rd, 0x10080, old_group | bit);
    write32(rd, priority_offset, old_priority & ~(255U << priority_shift));
    write32(rd, config_offset, old_config & ~edge_bit);
    sync();
    r->group = read32(rd, 0x10080);
    r->priority = (read32(rd, priority_offset) >> priority_shift) & 255;
    r->config = read32(rd, config_offset);
    r->detail = 1;
    if (single_state && !(r->group & bit)) goto restore;
    r->detail = 2;
    if ((r->config & edge_bit) || r->priority) goto restore;
    WRITE(IGRPEN1, 0);
    WRITE(CTLR, old_ctl & ~2ULL); /* ICC_CTLR_EL1.EOImode is bit 1, not bit 0. */
    sync();
    r->detail = 3;
    if (READ(CTLR) & 2) goto restore;
    WRITE(BPR1, 0);
    WRITE(PMR, 0x10); /* Only the highest priority is eligible during the probe. */
    r->pmr = READ(PMR);
    r->detail = 4;
    /* A Secure firmware mask can make NS PMR RAZ/WI; do not claim routing
     * works merely because the timer's priority register reads as zero. */
    if (!r->pmr) { status = -2; goto restore; }
    write32(dist, 0, dist_ctl | 2);
    write32(rd, 0x10100, bit);
    sync();
    WRITE(IGRPEN1, 1);
    sync();
    r->enabled = read32(rd, 0x10100);
    r->detail = 5;
    /* Enable readback proves that this PPI is accessible to NS. Secure PPIs
     * are RAZ/WI, even though an unreadable priority also appears as zero. */
    if (!(r->enabled & bit)) { status = -2; goto restore; }
    r->detail = 6;
    if (!(READ(IGRPEN1) & 1) || !(read32(dist, 0) & 2)) goto restore;
    r->detail = 0;
    lk_gic_test_irq_seen = ~(lk_u64)0;
    WRITE("vbar_el1", (lk_uptr)lk_gic_test_vectors);
    sync();
    STAGE(6);
    lk_u64 start = lk_cpu_ticks();
    /* CNTV_CVAL uses the virtual counter; timeout measurements use CNTPCT. */
    WRITE("cntv_cval_el0", READ("cntvct_el0") + r->frequency / 100);
    WRITE("cntv_ctl_el0", 1);
    sync();
    __asm__ volatile("msr daifclr, #2\n\tisb" ::: "memory");
    while (lk_gic_test_irq_seen == ~(lk_u64)0 && lk_cpu_ticks() - start < timeout)
        __asm__ volatile("nop");
    __asm__ volatile("msr daifset, #2\n\tisb" ::: "memory");
    r->elapsed_us = lk_cpu_ticks_to_us(lk_cpu_ticks() - start, r->frequency);
    r->intid = (lk_u32)lk_gic_test_irq_seen & 0xffffff;
    status = r->intid == irq ? 0 : -1;
restore:
    WRITE("cntv_ctl_el0", 0);
    sync();
    WRITE("vbar_el1", old_vbar);
    WRITE(IGRPEN1, 0);
    write32(rd, 0x10180, bit);
    if (wait_clear(rd, 0, 8, timeout)) status = -1;
    write32(rd, 0x10280, bit); /* Clear only the diagnostic timer's pending state. */
    if (single_state) write32(rd, 0x10080, old_group);
    write32(rd, priority_offset, old_priority);
    write32(rd, config_offset, old_config);
    if (old_enable & bit) write32(rd, 0x10100, bit);
    write32(dist, 0, dist_ctl);
    if (wait_clear(dist, 0, 0x80000000, timeout)) status = -1;
    WRITE(CTLR, old_ctl);
    WRITE(BPR1, old_bpr);
    WRITE(PMR, old_pmr);
    WRITE(IGRPEN1, old_group_enable);
    WRITE("cntv_cval_el0", old_cval);
    WRITE("cntv_ctl_el0", old_timer);
    write32(rd, 0x14, old_waker);
    sync();
    if (old_waker & 2) {
        lk_u64 start = lk_cpu_ticks();
        while (!(read32(rd, 0x14) & 4)) {
            if (lk_cpu_ticks() - start >= timeout) { r->stage = 8; status = -1; break; }
        }
    } else if (wait_clear(rd, 0x14, 4, timeout)) { r->stage = 8; status = -1; }
    if (READ("vbar_el1") != old_vbar || READ(PMR) != old_pmr || READ(BPR1) != old_bpr ||
        READ(CTLR) != old_ctl || READ(IGRPEN1) != old_group_enable ||
        READ("cntv_cval_el0") != old_cval || (READ("cntv_ctl_el0") & 3) != (old_timer & 3) ||
        (read32(rd, 0x10100) & bit) != (old_enable & bit) ||
        (read32(rd, 0x10300) & bit) || (read32(rd, 0x10200) & bit) ||
        read32(rd, 0x10080) != old_group || read32(rd, 0x10d00) != old_modifier ||
        read32(rd, priority_offset) != old_priority || read32(rd, config_offset) != old_config ||
        (read32(rd, 0x14) & 2) != (old_waker & 2) ||
        (read32(dist, 0) & ~0x80000000U) != (dist_ctl & ~0x80000000U)) {
        r->stage = 8; status = -1;
    }
    if (!status) STAGE(7);
    return status;
}
