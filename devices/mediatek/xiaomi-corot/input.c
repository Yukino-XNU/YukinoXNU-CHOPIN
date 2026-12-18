#include <lk/memu.h>
#include <lk/cpu.h>
#include <lk/log.h>
#include <platform/keys.h>

/* corot wiring: keypad slot 0=volume-down; SPMI slave 4=MT6363.
 * Captured stock LK's key table at payload +0xbcf80 specifies TOPSTATUS
 * 0x1e, mask 1, shift 1 (power), shift 3 (home, wired to volume-up). */
static struct lk_pmif pmif;
static struct lk_key_edges edges;
static lk_u64 interval, last_poll;
static lk_u32 supported;
static unsigned char pmic_id;

static void pmic_failure(void)
{
    lk_puts("YukinoXNU: PMIC keys unavailable id="); lk_puthex(pmic_id);
    lk_puts(" stage="); lk_putdec(pmif.stage);
    lk_puts(" status="); lk_puthex(pmif.status); lk_puts("\n");
    supported &= LK_KEY_DOWN;
}

int lk_device_memu_input_init(void)
{
    supported = 0;
    pmic_id = 0;
    lk_u32 frequency = lk_cpu_counter_frequency(), matrix;
    if (frequency < 1000 || frequency > 1000000000) return -2;
    interval = frequency / 200; /* At most 200 status transactions per second. */
    last_poll = lk_cpu_ticks();
    lk_key_edges_init(&edges, (lk_u64)frequency * 30 / 1000);
    lk_puts("YukinoXNU: initializing corot keypad / MT6363 keys\n");
    if (!mt6985_keypad_state(&matrix)) {
        supported |= LK_KEY_DOWN;
        lk_debug_event("keys.keypad.raw", matrix);
    }
    unsigned char status;
    if (!mt6985_pmif_open(&pmif) && !lk_pmif_read8(&pmif, 4, 0xb, &pmic_id) && pmic_id == 0x63 &&
        !lk_pmif_read8(&pmif, 4, 0x1e, &status)) {
        supported |= LK_KEY_UP | LK_KEY_POWER;
        lk_debug_event("keys.pmic.raw", status);
    } else {
        lk_debug_event("keys.pmic.id", pmic_id);
        pmic_failure();
    }
    lk_puts("YukinoXNU: menu keys:");
    if (supported & LK_KEY_UP) lk_puts(" volume-up");
    if (supported & LK_KEY_DOWN) lk_puts(" volume-down");
    if (supported & LK_KEY_POWER) lk_puts(" power");
    lk_puts(" (release keys before use)\n");
    return supported ? 0 : -2;
}

enum lk_memu_key lk_device_memu_poll(void)
{
    lk_u64 now = lk_cpu_ticks();
    if (!supported || now - last_poll < interval) return LK_MEMU_NONE;
    last_poll = now;
    lk_u32 pressed = 0, matrix;
    int invalid = 0;
    if (supported & LK_KEY_DOWN) {
        if (mt6985_keypad_state(&matrix)) { supported &= ~LK_KEY_DOWN; invalid = 1; }
        else if (!(matrix & 1)) pressed |= LK_KEY_DOWN;
    }
    if (supported & (LK_KEY_UP | LK_KEY_POWER)) {
        unsigned char status;
        if (lk_pmif_read8(&pmif, 4, 0x1e, &status)) { pmic_failure(); invalid = 1; }
        else {
            if (!(status & 2)) pressed |= LK_KEY_POWER;
            if (!(status & 8)) pressed |= LK_KEY_UP;
        }
    }
    /* A failed sample must never become a release/press confirmation edge. */
    return lk_key_edges_update(&edges, invalid ? ~0U : pressed, now);
}
