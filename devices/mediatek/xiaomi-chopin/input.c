#include <lk/memu.h>
#include <lk/boot.h>
#include <lk/fdt.h>
#include <lk/cpu.h>
#include <platform/chopin_keys.h>

#ifdef LK_CHOPIN_QEMU_INPUT
int lk_device_memu_input_init(void) { return 0; }
enum lk_memu_key lk_device_memu_poll(void)
{
    static int sent;
    if (sent++) return LK_MEMU_NONE;
    return LK_MEMU_CONFIRM;
}
#else
static struct chopin_keypad keypad;
static struct lk_key_edges edges;
static struct lk_fdt tree;
static int initialized;

int lk_device_memu_input_init(void)
{
    if (!lk_boot_status.args[0] ||
        lk_fdt_open((const void *)(lk_uptr)lk_boot_status.args[0],
                    LK_FDT_MAX_SIZE, &tree) ||
        chopin_keypad_init(&keypad, &tree)) return -1;
    lk_key_edges_init(&edges, lk_cpu_counter_frequency() / 50u);
    initialized = 1;
    return 0;
}

enum lk_memu_key lk_device_memu_poll(void)
{
    if (!initialized) return LK_MEMU_NONE;
    lk_u32 pressed = 0;
    if (chopin_keypad_sample(&keypad, &pressed, 0)) return LK_MEMU_NONE;
    enum lk_memu_key edge = lk_key_edges_update(&edges, pressed, lk_cpu_ticks());
    /* Single-entry first-boot menu: volume-up confirms; volume-down navigates. */
    if (edge == LK_MEMU_UP) return LK_MEMU_CONFIRM;
    return edge;
}
#endif
