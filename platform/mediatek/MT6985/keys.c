#include <platform/keys.h>
#include <lk/cpu.h>
#include <lk/log.h>
#include <lk/probe.h>

int mt6985_keypad_state(lk_u32 *state)
{
    lk_u32 enabled;
    if (!state || lk_probe_read16((const volatile __UINT16_TYPE__ *)(lk_uptr)0x1c00e024, &enabled) ||
        !(enabled & 1)) return -1;
    return lk_probe_read16((const volatile __UINT16_TYPE__ *)(lk_uptr)0x1c00e004, state);
}

static int pmif_read(void *context, lk_u32 offset, lk_u32 *value)
{
    (void)context;
    if ((offset & 3) || offset > 0x8fb) return -1;
    return lk_probe_read32((const volatile lk_u32 *)(lk_uptr)(0x1c804000 + offset), value);
}
static int pmif_write(void *context, lk_u32 offset, lk_u32 value)
{
    (void)context;
    /* AP SWINF2, MT6985 layout. Expose no PMIC write-data or reset registers. */
    if (offset != 0x880 && offset != 0x8a4) return -1;
    if ((offset == 0x880 && (value & (1U << 29))) || (offset == 0x8a4 && value != 1)) return -1;
    return lk_probe_write32((volatile lk_u32 *)(lk_uptr)(0x1c804000 + offset), value);
}
static lk_u64 ticks(void *context) { (void)context; return lk_cpu_ticks(); }

int mt6985_pmif_open(struct lk_pmif *bus)
{
    if (!bus) return -1;
    *bus = (struct lk_pmif){0};
    lk_u32 init = 0, issue = 0, frequency = lk_cpu_counter_frequency();
    bus->stage = 10;
    if (frequency < 1000 || frequency > 1000000000 || pmif_read(0, 0, &init)) return -1;
    bus->stage = 11; bus->status = init;
    if (pmif_read(0, 0x3b8, &issue)) return -1;
    lk_debug_event("keys.pmif.init", init);
    lk_debug_event("keys.pmif.issue", issue);
    if (!(init & 1) || !(issue & 1)) { bus->stage = 12; bus->status = issue; return -1; }
    *bus = (struct lk_pmif){.read32 = pmif_read, .write32 = pmif_write, .ticks = ticks,
                          .timeout = frequency / 200, .channel = 0x880};
    return 0;
}
