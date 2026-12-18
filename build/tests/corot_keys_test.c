#include <lk/memu.h>
#include <lk/pmif.h>
#include <platform/keys.h>
#include <assert.h>
#include <stdio.h>

static lk_u64 now, bus_time;
static lk_u32 matrix = 0xffff, top = 0xff, state, data, commands, stall, bad_id;
lk_u32 lk_cpu_counter_frequency(void) { return 1000; }
lk_u64 lk_cpu_ticks(void) { return now; }
int mt6985_keypad_state(lk_u32 *value) { *value = matrix; return 0; }
void lk_puts(const char *text) { (void)text; }
void lk_putdec(lk_u64 value) { (void)value; }
void lk_puthex(lk_u64 value) { (void)value; }
static lk_u64 ticks(void *context) { (void)context; return ++bus_time; }
static int read32(void *context, lk_u32 offset, lk_u32 *value)
{
    (void)context;
    if (offset == 0x8a8) *value = state << 1;
    else { assert(offset == 0x894 && state == 6); *value = data; }
    return 0;
}
static int write32(void *context, lk_u32 offset, lk_u32 value)
{
    (void)context;
    if (offset == 0x880) {
        assert(state == 0 && (value & 0xffff0000) == 0xc4000000);
        ++commands;
        lk_u32 reg = value & 0xffff;
        assert(reg == 0xb || reg == 0x1e);
        data = reg == 0xb ? (bad_id ? 0xff : 0x63) : top;
        state = stall ? 2 : 6;
    } else { assert(offset == 0x8a4 && value == 1 && state == 6); state = 0; }
    return 0;
}
int mt6985_pmif_open(struct lk_pmif *bus)
{
    state = 0;
    *bus = (struct lk_pmif){.read32 = read32, .write32 = write32, .ticks = ticks,
                            .timeout = 5, .channel = 0x880};
    return 0;
}
static void sample(lk_u64 time, lk_u32 keys, enum lk_memu_key expected)
{
    now = time; matrix = keys & LK_KEY_DOWN ? 0xfffe : 0xffff;
    top = 0xff & ~(keys & LK_KEY_UP ? 8 : 0) & ~(keys & LK_KEY_POWER ? 2 : 0);
    assert(lk_device_memu_poll() == expected);
}
int main(void)
{
    top &= ~2U; /* Boot with power held. */
    assert(!lk_device_memu_input_init());
    sample(5, LK_KEY_POWER, LK_MEMU_NONE); sample(35, LK_KEY_POWER, LK_MEMU_NONE);
    sample(40, 0, LK_MEMU_NONE); sample(70, 0, LK_MEMU_NONE);
    sample(75, LK_KEY_UP, LK_MEMU_NONE); sample(105, LK_KEY_UP, LK_MEMU_UP);
    sample(110, 0, LK_MEMU_NONE); sample(140, 0, LK_MEMU_NONE);
    sample(145, LK_KEY_DOWN, LK_MEMU_NONE); sample(175, LK_KEY_DOWN, LK_MEMU_DOWN);
    sample(180, 0, LK_MEMU_NONE); sample(210, 0, LK_MEMU_NONE);
    sample(215, LK_KEY_POWER, LK_MEMU_NONE); sample(245, LK_KEY_POWER, LK_MEMU_CONFIRM);
    sample(250, LK_KEY_POWER, LK_MEMU_NONE);
    unsigned count = commands;
    sample(251, 0, LK_MEMU_NONE); assert(commands == count); /* Poll rate bounded. */
    stall = 1;
    sample(255, 0, LK_MEMU_NONE); count = commands;
    sample(260, LK_KEY_DOWN, LK_MEMU_NONE); sample(290, LK_KEY_DOWN, LK_MEMU_NONE);
    sample(295, 0, LK_MEMU_NONE); sample(325, 0, LK_MEMU_NONE);
    sample(330, LK_KEY_DOWN, LK_MEMU_NONE); sample(360, LK_KEY_DOWN, LK_MEMU_DOWN);
    assert(commands == count); /* Poisoned PMIF is not repeatedly touched. */
    stall = 0; bad_id = 1; assert(!lk_device_memu_input_init());
    sample(365, 0, LK_MEMU_NONE); sample(395, 0, LK_MEMU_NONE);
    sample(400, LK_KEY_POWER, LK_MEMU_NONE); sample(430, LK_KEY_POWER, LK_MEMU_NONE);
    puts("corot keys: real mapping, held power, throttle, partial availability and failed-bus isolation passed");
}
