#include <lk/memu.h>

/* Synthetic QEMU virt only. UART w/s/Enter, or ANSI arrows/Enter. */
static lk_u32 escape;
int lk_device_memu_input_init(void) { escape = 0; return 0; }
enum lk_memu_key lk_device_memu_poll(void)
{
    volatile lk_u32 *data = (volatile lk_u32 *)(lk_uptr)0x09000000;
    volatile lk_u32 *flags = (volatile lk_u32 *)(lk_uptr)0x09000018;
    if (*flags & (1U << 4)) return LK_MEMU_NONE;
    lk_u32 value = *data;
    if (value & 0xf00) { escape = 0; return LK_MEMU_NONE; }
    unsigned char ch = (unsigned char)value;
    if (ch == 27) { escape = 1; return LK_MEMU_NONE; }
    if (escape == 1 && ch == '[') { escape = 2; return LK_MEMU_NONE; }
    if (escape == 2) {
        escape = 0;
        return ch == 'A' ? LK_MEMU_UP : ch == 'B' ? LK_MEMU_DOWN : LK_MEMU_NONE;
    }
    escape = 0;
    if (ch == 'w' || ch == 'W') return LK_MEMU_UP;
    if (ch == 's' || ch == 'S') return LK_MEMU_DOWN;
    return ch == '\r' || ch == '\n' ? LK_MEMU_CONFIRM : LK_MEMU_NONE;
}
