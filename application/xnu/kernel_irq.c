#include <lk/gic.h>
#include <lk/xnu_irq.h>
#include <arm/cpu_data.h>
#include <arm/cpu_data_internal.h>
#include <kern/clock.h>
#include <kern/debug.h>
#include <kern/misc_protos.h>
#include <kern/timer_call.h>
#include <machine/machine_routines.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm/protos.h>
#include <pexpert/device_tree.h>
#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static struct lk_memory_range distributor, redistributors;
static volatile unsigned selftest_callbacks;

struct yukino_spi_slot { unsigned intid; yukino_spi_handler_t fn; void *ctx; };
static struct yukino_spi_slot g_spi_slots[8];

int yukino_gic_register_spi(unsigned intid, yukino_spi_handler_t handler, void *ctx)
{
    if (intid < 32 || intid >= 1020) return -1;
    int free_idx = -1;
    for (int i = 0; i < 8; ++i) {
        if (g_spi_slots[i].intid == intid) {
            g_spi_slots[i].fn = handler;
            g_spi_slots[i].ctx = ctx;
            if (!handler) g_spi_slots[i].intid = 0;
            return 0;
        }
        if (!g_spi_slots[i].intid && free_idx < 0) free_idx = i;
    }
    if (!handler) return 0;
    if (free_idx < 0) return -2;
    g_spi_slots[free_idx].intid = intid;
    g_spi_slots[free_idx].fn = handler;
    g_spi_slots[free_idx].ctx = ctx;
    return 0;
}

int yukino_gic_enable_spi(unsigned intid, int level_high)
{
    if (!distributor.base || intid < 32 || intid >= 1020) return -1;
    unsigned bank = (intid / 32) * 4;
    uint32_t bit = 1U << (intid % 32);
    if (distributor.size < 0x6008U + (size_t)intid * 8U) return -2;
    volatile uint32_t *d = (volatile uint32_t *)(lk_uptr)distributor.base;
    volatile uint64_t *r64 = (volatile uint64_t *)(lk_uptr)(distributor.base + 0x6000U);
    d[(0x080 + bank) / 4] |= bit; /* GICD_IGROUPR: Group 1 NS */
    d[(0x400 + (intid / 4) * 4) / 4] &= ~(0xFFU << ((intid % 4) * 8)); /* GICD_IPRIORITYR=0x00 (< ICC_PMR_EL1=0x10) */
    unsigned cfg_off = 0xC00 + (intid / 16) * 4;
    unsigned cfg_sh = (intid % 16) * 2 + 1;
    uint32_t cfg = d[cfg_off / 4];
    if (level_high) cfg &= ~(1U << cfg_sh); else cfg |= (1U << cfg_sh);
    d[cfg_off / 4] = cfg; /* GICD_ICFGR */
    uint64_t aff = __builtin_arm_rsr64("MPIDR_EL1") & 0xFF00FFFFFFULL;
    r64[intid] = aff; /* GICD_IROUTER: route to current CPU */
    d[(0x280 + bank) / 4] = bit; /* GICD_ICPENDR: clear stale pending */
    d[(0x100 + bank) / 4] = bit; /* GICD_ISENABLER: enable SPI */
    __asm__ volatile("dsb sy" ::: "memory");
    for (unsigned spins = 0; spins < 100000U; ++spins) {
        if (!(d[0] & 0x80000000U)) return (d[(0x100 + bank) / 4] & bit) ? 0 : -3;
    }
    return -4;
}

int yukino_gic_dispatch_spi(unsigned intid)
{
    for (int i = 0; i < 8; ++i) {
        if (g_spi_slots[i].intid == intid && g_spi_slots[i].fn) {
            g_spi_slots[i].fn(intid, g_spi_slots[i].ctx);
            return 1;
        }
    }
    return 0;
}

int yukino_gic_mask_spi(unsigned irq)
{
    if(!distributor.base || irq<32 || irq>=1020)return -1;
    unsigned bank=(irq/32)*4;uint32_t bit=1U<<(irq%32);
    if(distributor.size<0x184U+bank)return -1;
    volatile uint32_t *d=(volatile uint32_t *)(lk_uptr)distributor.base;
    d[(0x180+bank)/4]=bit; /* GICD_ICENABLER: W1C, only this SPI. */
#if defined(__aarch64__)
    __asm__ volatile("dsb sy":::"memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
    for(unsigned spins=0;spins<100000;++spins){
        if(!(d[0]&0x80000000U))return (d[(0x100+bank)/4]&bit)?-1:0;
    }
    return -1;
}

static void selftest_timer(timer_call_param_t unused0, timer_call_param_t unused1)
{
    (void)unused0; (void)unused1;
    ++selftest_callbacks;
}

void yukino_gic_init(void)
{
    if (!distributor.base) {
        DTEntry node;
        const void *value;
        unsigned size;
        if (SecureDTLookupEntry(NULL, "/arm-io/gic", &node) != kSuccess ||
            SecureDTGetProperty(node, "reg", &value, &size) != kSuccess || size != 32)
            panic("YukinoXNU: missing GICv3 ADT resources");
        const uint64_t *reg = value;
        uint64_t soc = pe_arm_get_soc_base_phys();
        if (!soc || reg[0] > UINT64_MAX - soc || reg[2] > UINT64_MAX - soc ||
            reg[1] < 0x10000 || reg[1] > 0x1000000 || reg[3] < 0x20000 || reg[3] > 0x10000000 ||
            reg[1] > UINT64_MAX - soc - reg[0] || reg[3] > UINT64_MAX - soc - reg[2])
            panic("YukinoXNU: invalid GICv3 ADT windows");
        distributor = (struct lk_memory_range){ml_io_map(soc + reg[0], reg[1]), reg[1]};
        redistributors = (struct lk_memory_range){ml_io_map(soc + reg[2], reg[3]), reg[3]};
    }
    int stage = lk_gic_group1_init(distributor, redistributors, 27, 1);
    if (stage) panic("YukinoXNU: Group1 timer setup failed stage=%d", stage);
}

void yukino_send_ipi(unsigned long long affinity)
{
    unsigned aff0 = affinity & 255;
    if (aff0 >= 16) panic("YukinoXNU: SGI range selector unsupported");
    uint64_t target = (((affinity >> 32) & 255) << 48) |
        (((affinity >> 16) & 255) << 32) | (((affinity >> 8) & 255) << 16) |
        (1ULL << 24) | (1ULL << aff0);
    __builtin_arm_dsb(DSB_ISHST);
    __builtin_arm_wsr64("ICC_SGI1R_EL1", target);
    __builtin_arm_isb(ISB_SY);
}

void yukino_send_self_ipi(void)
{ yukino_send_ipi(__builtin_arm_rsr64("MPIDR_EL1")); }

void yukino_gic_selftest(void)
{
    int enabled = 0;
    if (!PE_parse_boot_argn("yukino-irq-test", &enabled, sizeof(enabled)) || !enabled) return;
    if (!ml_get_interrupts_enabled()) panic("YukinoXNU: timer selftest needs IRQs enabled");
    /* Request real native timer callbacks instead of depending on incidental
     * scheduler ticks during console setup. The normal queue programs the
     * timer, and rtclock_intr must service each separate future deadline. */
    const volatile uint64_t *timer_events = &getCpuDatap()->cpu_stat.timer_cnt;
    uint64_t before = *timer_events;
    timer_call_data_t call;
    timer_call_setup(&call, selftest_timer, NULL);
    selftest_callbacks = 0;
    for (unsigned target = 1; target <= 3; ++target) {
        uint64_t fire, timeout;
        nanoseconds_to_deadline(1000000, &fire);
        nanoseconds_to_deadline(500000000, &timeout);
        timer_call_enter(&call, fire, TIMER_CALL_SYS_CRITICAL | TIMER_CALL_LOCAL);
        while (selftest_callbacks < target) {
            if (mach_absolute_time() >= timeout) {
                timer_call_cancel(&call);
                panic("YukinoXNU: XNU virtual timer IRQ selftest timed out events=%llu callbacks=%u",
                    *timer_events - before, selftest_callbacks);
            }
            __asm__ volatile("yield" ::: "memory");
        }
    }
    timer_call_cancel(&call);
    if (*timer_events - before < 3)
        panic("YukinoXNU: native timer callbacks did not traverse rtclock_intr");
    printf("YukinoXNU: XNU Group1 timer IRQ selftest PASS delivered>=3\n");
}
#if defined(__clang__)
#pragma clang attribute pop
#endif
