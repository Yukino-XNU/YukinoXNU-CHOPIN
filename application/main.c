#include <lk/boot.h>
#include <lk/fdt.h>
#include <lk/platform.h>
#include <lk/device.h>
#include <lk/log.h>
#include <lk/pstore.h>
#ifdef LK_DIAGNOSTIC_PMSG
#include <lk/pmsg_diag.h>
#endif
#ifdef LK_CHOPIN_ENTRY_CAPTURE
#include <platform/mt6893_diag.h>
#endif
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
#include <lk/terminal.h>
#endif
#include <lk/cpu.h>
#include <lk/font.h>
#ifdef LK_M17_WDT_READONLY
#include <platform/wdt_probe.h>
#endif
#if defined(LK_M20D_ONESHOT) || defined(LK_M20H_KEYAUTH_WDT)
#include <platform/wdt_oneshot.h>
#endif
#ifdef LK_M20F_QEMU_SELFTEST
#include <platform/keyauth.h>
#endif
#ifdef LK_M20G_KEYPAD
#include <platform/keyprobe.h>
#endif
#ifdef LK_M20L_WDT_SERVICE
#include <platform/wdt_service.h>
#endif
#if defined(LK_M21_GIC_PROBE) || defined(LK_M21B_GIC_HW)
#include <platform/gic_probe.h>
#endif
#ifdef LK_M14_TEXT_CONSOLE
#include <lk/simplefb.h>
#include <lk/simplefb_draw.h>
#include <lk/text8.h>
#endif
#include <lk/hardware.h>
#include <lk/smp.h>
#include <lk/memu.h>
#include <lk/xnu.h>
#include <lk/terminal.h>
#include <lk/xnu_payload.h>
#include <lk/xnu_trace.h>
#include <lk/probe.h>
#include <platform/gic_runtime.h>
#ifdef LK_DIAGNOSTIC_IRQ
#include <lk/gic.h>
#include <platform/gic_runtime.h>
#endif
#include <lk/entropy.h>
#if defined(LK_DIAGNOSTIC_RNG) || defined(LK_PLATFORM_SECURE_RNG)
#include <lk/secure_rng.h>
#endif

extern char __image_start[] __attribute__((visibility("hidden")));
extern char __image_end[] __attribute__((visibility("hidden")));
extern char __core_end[] __attribute__((visibility("hidden")));

volatile struct lk_boot_status lk_boot_status;
static struct lk_memory_map memory_map;
static struct lk_fdt boot_tree;
static struct lk_fb_console framebuffer_console;
static struct lk_fb_glyph_cache glyph_cache __attribute__((section(".scratch"), aligned(8)));
static lk_u32 counter_frequency;
static lk_u64 boot_ticks, first_frame_us;
static struct lk_hardware_info hardware;
static struct lk_smp_result smp_result;
static struct lk_xnu_boot xnu_boot;
static struct lk_memu boot_menu;
#if defined(LK_CHOPIN_NATIVE_XNU) && !defined(LK_CHOPIN_QEMU_AFFINITY)
static int smp_secondaries_off(void);
#endif
#if defined(LK_CHOPIN_MINIMAL) || defined(LK_DIAGNOSTIC_PMSG)
static int minimal_pmsg_status = -99;
#endif

#ifdef LK_CHOPIN_ENTRY_DIAGNOSTIC
void lk_platform_diagnostic_stage(lk_u32 stage, int ok);
void lk_platform_persist_marker(void);
void lk_platform_display_banner(void);
void lk_platform_watchdog_step(void);
#ifdef LK_DIAGNOSTIC_PMSG
const char *lk_platform_build_tag(void);
lk_u32 lk_platform_pmsg_session(void);
#endif
#define LK_STAGE_REPORT(stage, ok) lk_platform_diagnostic_stage((stage), (ok))
#define LK_PERSIST_MARKER() lk_platform_persist_marker()
#define LK_DISPLAY_BANNER() lk_platform_display_banner()
#define LK_WATCHDOG_STEP() lk_platform_watchdog_step()
#define LK_PERSIST_MARKER() lk_platform_persist_marker()
#define LK_DISPLAY_BANNER() lk_platform_display_banner()
#define LK_WATCHDOG_STEP() lk_platform_watchdog_step()
#define LK_PERSIST_MARKER() lk_platform_persist_marker()
#define LK_DISPLAY_BANNER() lk_platform_display_banner()
#define LK_WATCHDOG_STEP() lk_platform_watchdog_step()
#define LK_PERSIST_MARKER() lk_platform_persist_marker()
#define LK_DISPLAY_BANNER() lk_platform_display_banner()
#define LK_WATCHDOG_STEP() lk_platform_watchdog_step()
#else
#define LK_STAGE_REPORT(stage, ok) ((void)0)
#define LK_PERSIST_MARKER() ((void)0)
#define LK_DISPLAY_BANNER() ((void)0)
#define LK_WATCHDOG_STEP() ((void)0)
#define LK_PERSIST_MARKER() ((void)0)
#define LK_DISPLAY_BANNER() ((void)0)
#define LK_WATCHDOG_STEP() ((void)0)
#define LK_PERSIST_MARKER() ((void)0)
#define LK_DISPLAY_BANNER() ((void)0)
#define LK_WATCHDOG_STEP() ((void)0)
#define LK_PERSIST_MARKER() ((void)0)
#define LK_DISPLAY_BANNER() ((void)0)
#define LK_WATCHDOG_STEP() ((void)0)
#endif
static struct lk_memu_entry boot_entry;
#if defined(LK_XNU_BOOTSTRAP) && defined(LK_DEBUG)
static void trace_hex(char *p, lk_u64 v)
{
    for (unsigned i = 0; i < 16; ++i) p[i] = "0123456789abcdef"[(v >> ((15-i)*4)) & 15];
}
/* Retained LK capsule: no FDT, allocation, serial or persistent-memory access.
 * Kernel bootstrap maps only this capsule, its pixels and display registers. */
static void xnu_early_trace(lk_u64 stage, lk_u64 esr, lk_u64 elr, lk_u64 far)
{
    if (stage >= 0x100 && stage <= 0x1ff) {
        char text[] = {(char)stage, 0};
        lk_simplefb_puts(text, &framebuffer_console); return;
    }
    char line[] = "YukinoXNU: XNU early stage=00\n";
    line[sizeof("YukinoXNU: XNU early stage=")-1] = "0123456789abcdef"[(stage >> 4) & 15];
    line[sizeof("YukinoXNU: XNU early stage=")] = "0123456789abcdef"[stage & 15];
    lk_simplefb_puts(line, &framebuffer_console);
    if ((stage >= 0xfb && stage <= 0xfd) || (stage >= 0xe0 && stage <= 0xe3) || stage==0x42) {
        char values[] = "A=0000000000000000 B=0000000000000000 C=0000000000000000\n";
        trace_hex(values+2, esr); trace_hex(values+21, elr); trace_hex(values+40, far);
        lk_simplefb_puts(values, &framebuffer_console);
    }
    if (stage == 0xff) {
        char fault[] = "ESR=0000000000000000 ELR=0000000000000000 FAR=0000000000000000\n";
        trace_hex(fault+4, esr); trace_hex(fault+25, elr); trace_hex(fault+46, far);
        lk_simplefb_puts(fault, &framebuffer_console);
    }
}
#endif

#ifdef LK_CHOPIN_MINIMAL_FB
static int fb_range_overlap(lk_u64 a, lk_u64 asz, lk_u64 b, lk_u64 bsz)
{
    if (!asz || !bsz) return 0;
    if (a + asz < a || b + bsz < b) return 1;
    return a < b + bsz && b < a + asz;
}
static lk_u64 fb_sctlr(void)
{
    lk_u64 value;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(value));
    return value;
}
__attribute__((unused)) static _Noreturn void fb_halt_no_end(void)
{
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
    lk_halt();
#else
    __asm__ volatile("dsb sy" ::: "memory");
    for (;;) __asm__ volatile("wfe");
#endif
}
static _Noreturn void fb_refuse_halt(void)
{
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
    lk_terminal_fb_refused();
#else
    fb_halt_no_end();
#endif
}
static int fb_emit_verified(unsigned char stage, const void *payload, unsigned char length)
{
#ifdef LK_CHOPIN_QEMU_FB_WRITE_BEGIN_FAIL
    if (stage == LK_PMSG_STAGE_FB_WRITE_BEGIN) return -5;
#endif
#ifdef LK_CHOPIN_QEMU_FB_WRITE_DONE_FAIL
    if (stage == LK_PMSG_STAGE_FB_WRITE_DONE) return -6;
#endif
#ifdef LK_CHOPIN_QEMU_FB_READBACK_FAIL
    if (stage == LK_PMSG_STAGE_FB_READBACK) return -7;
#endif
    return lk_pmsg_diag_emit_verified(stage, lk_cpu_ticks(), payload, length);
}
static void fb_emit_or_halt(unsigned char stage, const void *payload, unsigned char length)
{
    if (!fb_emit_verified(stage, payload, length)) return;
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
    if (stage == LK_PMSG_STAGE_FB_WRITE_BEGIN) lk_terminal_pmsg_begin_emit_failed();
    else if (stage == LK_PMSG_STAGE_FB_WRITE_DONE) lk_terminal_fb_write_done_emit_failed();
    else if (stage == LK_PMSG_STAGE_FB_READBACK) lk_terminal_fb_readback_failed();
    else lk_halt();
#else
    fb_halt_no_end();
#endif
}

#ifdef LK_M12_FB_DIAGNOSTIC
struct fb_check_payload {
    lk_u32 check;
    int result;
    lk_u64 base;
    lk_u64 size;
    char node[8];
};
_Static_assert(sizeof(struct fb_check_payload) == 32u, "fb check payload");
static void fb_check_emit(unsigned char stage, lk_u32 check, int result,
                          lk_u64 base, lk_u64 size, const char *node)
{
    struct fb_check_payload payload;
    for (lk_u32 i = 0; i < sizeof(payload); ++i) ((unsigned char *)&payload)[i] = 0;
    payload.check = check; payload.result = result; payload.base = base; payload.size = size;
    if (node) for (lk_u32 i = 0; i < sizeof(payload.node) && node[i]; ++i) payload.node[i] = node[i];
    fb_emit_or_halt(stage, &payload, sizeof(payload));
}
static _Noreturn void fb_check_fail(unsigned char stage, lk_u32 check, int result,
                                    lk_u64 base, lk_u64 size, const char *node)
{
    fb_check_emit(stage, check, result, base, size, node);
    fb_refuse_halt();
}
#endif
#ifdef LK_M14_TEXT_CONSOLE
static const char lk_m14_lines[7][9] = {
    "YUKINO", "LK OK", "CHOPIN", "EL1 OK", "PMSG OK", "FB OK", "BUILD"
};
#define LK_M14_LINE_STRIDE 9u
#define LK_M14_LINE_COUNT 7u
#define LK_M14_TEXT_PIXELS 64u
#define LK_M14_TEXT_BYTES (LK_M14_TEXT_PIXELS * LK_M14_TEXT_PIXELS * 4u)
#endif
struct fb_write_info {
    lk_u64 start;
    lk_u64 end_exclusive;
    lk_u32 payload_bytes;
    lk_u32 address_span;
    lk_u32 row_span;
    lk_u32 completed_bytes;
};
_Static_assert(sizeof(struct fb_write_info) == 32u, "fb write info");

static _Noreturn void minimal_pmsg_fallback(const struct lk_fdt *tree,
    const struct lk_memory_range *pstore1, const struct lk_memory_range *pstore2,
    const struct lk_memory_range *extra, lk_u32 extra_count)
{
    struct lk_fb_target target;
    if (lk_device_framebuffer_target(tree, &target)) lk_terminal_pmsg_fallback_refused();
    const lk_u32 pixels = 64;
    const lk_u32 address_span = (pixels - 1u) * target.pitch + pixels * 4u;
    const lk_u32 row_span = pixels * target.pitch;
    if (target.frame_index != 2 || target.frame_address < target.base ||
        row_span > target.frame_size ||
        target.frame_address + row_span > target.base + target.size ||
        target.frame_address + address_span < target.frame_address)
        lk_terminal_pmsg_fallback_refused();
    if (lk_device_framebuffer_check_write(tree, &target, target.frame_address, row_span))
        lk_terminal_pmsg_fallback_refused();
    if (fb_range_overlap(target.frame_address, row_span,
            (lk_u64)(lk_uptr)__image_start, (lk_u64)(lk_uptr)__image_end - (lk_u64)(lk_uptr)__image_start))
        lk_terminal_pmsg_fallback_refused();
    if (fb_range_overlap(target.frame_address, row_span,
            (lk_u64)(lk_uptr)tree->data, (lk_u64)tree->total_size))
        lk_terminal_pmsg_fallback_refused();
    if (pstore1 && fb_range_overlap(target.frame_address, row_span, pstore1->base, pstore1->size))
        lk_terminal_pmsg_fallback_refused();
    if (pstore2 && fb_range_overlap(target.frame_address, row_span, pstore2->base, pstore2->size))
        lk_terminal_pmsg_fallback_refused();
    for (lk_u32 i = 0; i < extra_count; ++i) {
        if (extra[i].base == target.base && extra[i].size == target.size) continue;
        if (fb_range_overlap(target.frame_address, row_span, extra[i].base, extra[i].size))
            lk_terminal_pmsg_fallback_refused();
    }
    if (fb_sctlr() & 0x5u) lk_terminal_pmsg_fallback_refused();
    struct lk_framebuffer text_fb = {.base = target.frame_address, .size = row_span,
        .width = 64, .height = 64, .stride = target.pitch, .format = LK_PIXEL_XRGB8888};
    if (lk_simplefb_validate(&text_fb)) lk_terminal_pmsg_fallback_refused();
    struct lk_fb_console c; c.framebuffer = text_fb;
    c.pixels = (volatile unsigned char *)(lk_uptr)target.frame_address;
    lk_fb_fill_rect(&c, 0, 0, 64, 64, 0x000000);
    static const char l1[] = "PMSG ERR";
    static const char l2sig[] = "SIG ERR";
    static const char l2range[] = "RNG ERR";
    static const char l3[] = "GIC STOP";
    const char *l2 = (minimal_pmsg_status == -2) ? l2sig : l2range;
    if (lk_text8_draw(&c, 0, 4, l1, 0xFFFFFFFFu) ||
        lk_text8_draw(&c, 0, 4 + LK_TEXT8_HEIGHT, l2, 0xFFFFFFFFu) ||
        lk_text8_draw(&c, 0, 4 + 2 * LK_TEXT8_HEIGHT, l3, 0xFFFFFFFFu))
        lk_terminal_pmsg_fallback_refused();
    __asm__ volatile("dsb sy" ::: "memory");
    lk_u32 p0 = *(volatile lk_u32 *)(lk_uptr)target.frame_address;
    lk_u32 p1 = *(volatile lk_u32 *)(lk_uptr)(target.frame_address + address_span - 4u);
    if (!p0 && !p1) lk_terminal_pmsg_fallback_refused();
    lk_terminal_pmsg_fallback_shown();
}

static void minimal_fb_probe_draw(const struct lk_fdt *tree,
    const struct lk_memory_range *pstore1, const struct lk_memory_range *pstore2,
    const struct lk_memory_range *extra, lk_u32 extra_count)
{
    /* The draw must never start unless PMSG is bound, writable and has
     * confirmed a record submission.  Bind status alone is not enough. */
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
    if (minimal_pmsg_status != 0 || !lk_pmsg_diag_ready())
        minimal_pmsg_fallback(tree, pstore1, pstore2, extra, extra_count);
#else
    if (minimal_pmsg_status != 0 || !lk_pmsg_diag_ready()) return;
#endif
    lk_u64 zero[4] = {0, 0, 0, 0};
    fb_emit_or_halt(LK_PMSG_STAGE_FB_PROBE_BEGIN, zero, sizeof(zero));
    struct lk_fb_target target;
    int status = lk_device_framebuffer_target(tree, &target);
    if (status) {
        lk_u64 refused[4] = {0x100u | (lk_u64)(lk_u32)status, 0, 0, 0};
        fb_emit_or_halt(LK_PMSG_STAGE_FB_REFUSED, refused, sizeof(refused));
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
        lk_terminal_fb_refused();
#endif
        return;
    }
    lk_u64 atag[4] = {target.base, target.size, target.frame_size,
                      ((lk_u64)target.width << 32) | target.height};
    fb_emit_or_halt(LK_PMSG_STAGE_FB_ATAG, atag, sizeof(atag));
    lk_u64 reserved[4] = {target.base, target.size, target.pitch, target.frame_address};
    fb_emit_or_halt(LK_PMSG_STAGE_FB_RESERVED, reserved, sizeof(reserved));
    lk_u64 frame2[4] = {target.frame_address, target.frame_size, 64, target.pitch};
    fb_emit_or_halt(LK_PMSG_STAGE_FB_FRAME2, frame2, sizeof(frame2));
    const lk_u32 pixels = 64;
    const lk_u32 payload_bytes = pixels * pixels * 4u;            /* 0x4000 */
    const lk_u32 address_span = (pixels - 1u) * target.pitch + pixels * 4u; /* 0x43000 */
    const lk_u32 row_span = pixels * target.pitch;                /* 0x44000 */
#ifdef LK_M12_FB_DIAGNOSTIC
    fb_check_emit(LK_PMSG_STAGE_FB_CHECK_BEGIN, 0, 0, target.frame_address, row_span, "BEGIN");
#endif
    if (target.frame_index != 2 || target.frame_address < target.base ||
        row_span > target.frame_size ||
        target.frame_address + row_span > target.base + target.size ||
        target.frame_address + address_span < target.frame_address) {
#ifdef LK_M12_FB_DIAGNOSTIC
        fb_check_fail(LK_PMSG_STAGE_FB_CHECK_RANGE, 4, -1, target.frame_address, row_span, "GEOM");
#endif
        fb_refuse_halt();
    }
#ifdef LK_M12_FB_DIAGNOSTIC
    struct lk_fb_check_result check_result;
    int check_rc = lk_device_framebuffer_check_write_detail(tree, &target,
        target.frame_address, row_span, &check_result);
    if (check_rc) {
        unsigned char stage = LK_PMSG_STAGE_FB_CHECK_INVALID;
        if (check_result.kind == LK_FB_CHECK_RESERVED_CONFLICT) stage = LK_PMSG_STAGE_FB_CHECK_RESERVED;
        else if (check_result.kind == LK_FB_CHECK_MEMRESERVE_CONFLICT) stage = LK_PMSG_STAGE_FB_CHECK_MEMRESERVE;
        fb_check_fail(stage, check_result.kind, (int)check_result.result,
                      check_result.conflict_base, check_result.conflict_size, check_result.node);
    }
#else
    if (lk_device_framebuffer_check_write(tree, &target, target.frame_address, row_span))
        fb_refuse_halt();
#endif
    if (fb_range_overlap(target.frame_address, row_span,
            (lk_u64)(lk_uptr)__image_start, (lk_u64)(lk_uptr)__image_end - (lk_u64)(lk_uptr)__image_start)) {
#ifdef LK_M12_FB_DIAGNOSTIC
        fb_check_fail(LK_PMSG_STAGE_FB_CHECK_BOOTDATA, 5, -1, target.frame_address, row_span, "IMAGE");
#endif
        fb_refuse_halt();
    }
    if (fb_range_overlap(target.frame_address, row_span,
            (lk_u64)(lk_uptr)tree->data, (lk_u64)tree->total_size)) {
#ifdef LK_M12_FB_DIAGNOSTIC
        fb_check_fail(LK_PMSG_STAGE_FB_CHECK_BOOTDATA, 5, -1, target.frame_address, row_span, "FDT");
#endif
        fb_refuse_halt();
    }
    if (pstore1 && fb_range_overlap(target.frame_address, row_span, pstore1->base, pstore1->size)) {
#ifdef LK_M12_FB_DIAGNOSTIC
        fb_check_fail(LK_PMSG_STAGE_FB_CHECK_BOOTDATA, 5, -1, target.frame_address, row_span, "PSTORE1");
#endif
        fb_refuse_halt();
    }
    if (pstore2 && fb_range_overlap(target.frame_address, row_span, pstore2->base, pstore2->size)) {
#ifdef LK_M12_FB_DIAGNOSTIC
        fb_check_fail(LK_PMSG_STAGE_FB_CHECK_BOOTDATA, 5, -1, target.frame_address, row_span, "PSTORE2");
#endif
        fb_refuse_halt();
    }
    for (lk_u32 i = 0; i < extra_count; ++i) {
        if (extra[i].base == target.base && extra[i].size == target.size) continue;
        if (fb_range_overlap(target.frame_address, row_span, extra[i].base, extra[i].size)) {
#ifdef LK_M12_FB_DIAGNOSTIC
            fb_check_fail(LK_PMSG_STAGE_FB_CHECK_BOOTDATA, 5, -1, target.frame_address, row_span, "EXTRA");
#endif
            fb_refuse_halt();
        }
    }
    lk_u64 sctlr = fb_sctlr();
#ifdef LK_CHOPIN_QEMU_FB_BAD_SCTLR
    sctlr |= 4u;   /* QEMU-only refusal-path test */
#endif
    if (sctlr & 0x5u) {
        lk_u64 refused[4] = {0x300u | (sctlr & 0x5u), sctlr, 0, 0};
        fb_emit_or_halt(LK_PMSG_STAGE_FB_REFUSED, refused, sizeof(refused));
#ifdef LK_M12_FB_DIAGNOSTIC
        fb_check_fail(LK_PMSG_STAGE_FB_CHECK_SCTLR, 6, (int)(sctlr & 0x5u), sctlr, 0, "SCTLR");
#endif
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
        lk_terminal_fb_refused();
#endif
        return;
    }
#ifdef LK_M12_FB_DIAGNOSTIC
    fb_check_emit(LK_PMSG_STAGE_FB_CHECK_PASSED, 7, 0, target.frame_address, row_span, "PASS");
#endif
#ifdef LK_M14_TEXT_CONSOLE
    struct lk_framebuffer text_fb = {
        .base = target.frame_address,
        .size = row_span,
        .width = LK_M14_TEXT_PIXELS,
        .height = LK_M14_TEXT_PIXELS,
        .stride = target.pitch,
        .format = LK_PIXEL_XRGB8888,
    };
    struct lk_fb_console text_console;
    lk_u32 text_glyphs = lk_text8_glyph_count(&lk_m14_lines[0][0], LK_M14_LINE_STRIDE, LK_M14_LINE_COUNT);
    /* Reuse the official framebuffer descriptor and draw layer, but do not
     * run the full official console init (which would clear/scroll the whole
     * scanout). This bounded 64x64 view is metadata-only until TEXT_BEGIN. */
    if (lk_simplefb_validate(&text_fb)) {
        lk_u64 refused[4] = {2, 0, target.frame_address, row_span};
        fb_emit_or_halt(LK_PMSG_STAGE_TEXT_REFUSED, refused, sizeof(refused));
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
        lk_terminal_fb_refused();
#endif
        return;
    }
    text_console.framebuffer = text_fb;
    text_console.pixels = (volatile unsigned char *)(lk_uptr)target.frame_address;
    {
        lk_u64 info[4] = {target.frame_address,
                          ((lk_u64)LK_M14_TEXT_PIXELS << 32) | LK_M14_TEXT_PIXELS,
                          ((lk_u64)target.pitch << 32) | LK_TEXT8_WIDTH,
                          ((lk_u64)LK_M14_LINE_COUNT << 32) | text_glyphs};
        fb_emit_or_halt(LK_PMSG_STAGE_TEXT_INIT, info, sizeof(info));
    }
#endif
    struct fb_write_info begin = {
        .start = target.frame_address,
        .end_exclusive = target.frame_address + address_span,
        .payload_bytes = payload_bytes,
        .address_span = address_span,
        .row_span = row_span,
        .completed_bytes = 0,
    };
    /* The first framebuffer store may only follow a confirmed WRITE_BEGIN. */
#ifdef LK_M12_FB_DIAGNOSTIC
    if (fb_emit_verified(LK_PMSG_STAGE_FB_WRITE_BEGIN, &begin, sizeof(begin))) {
        fb_check_emit(LK_PMSG_STAGE_FB_BEGIN_EMIT_FAILED, 8, -1, target.frame_address, row_span, "BEGIN");
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
        lk_terminal_pmsg_begin_emit_failed();
#endif
    }
#else
    fb_emit_or_halt(LK_PMSG_STAGE_FB_WRITE_BEGIN, &begin, sizeof(begin));
#endif
#ifdef LK_M14_TEXT_CONSOLE
    lk_u64 text_begin[4] = {target.frame_address, LK_M14_TEXT_BYTES,
                            text_glyphs, LK_M14_LINE_COUNT};
    fb_emit_or_halt(LK_PMSG_STAGE_TEXT_BEGIN, text_begin, sizeof(text_begin));
    lk_fb_fill_rect(&text_console, 0, 0, LK_M14_TEXT_PIXELS, LK_M14_TEXT_PIXELS, 0x000000);
    for (lk_u32 line = 0; line < LK_M14_LINE_COUNT; ++line) {
        int tx = 0;
        int ty = 4 + (int)line * LK_TEXT8_HEIGHT;
        if (lk_text8_draw(&text_console, tx, ty, lk_m14_lines[line], 0xFFFFFFFFu)) {
            lk_u64 refused[4] = {3, 0, target.frame_address, row_span};
            fb_emit_or_halt(LK_PMSG_STAGE_TEXT_REFUSED, refused, sizeof(refused));
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
            lk_terminal_fb_refused();
#endif
            return;
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    lk_u32 completed = LK_M14_TEXT_BYTES;
    {
        lk_u64 done[4] = {completed, text_glyphs, 0, 0};
        fb_emit_or_halt(LK_PMSG_STAGE_TEXT_DONE, done, sizeof(done));
    }
    struct fb_write_info done = begin;
    done.completed_bytes = completed;
    fb_emit_or_halt(LK_PMSG_STAGE_FB_WRITE_DONE, &done, sizeof(done));
    lk_u64 readback[4] = {target.frame_address,
                          *(volatile lk_u32 *)(lk_uptr)(target.frame_address),
                          *(volatile lk_u32 *)(lk_uptr)(target.frame_address + address_span - 4u),
                          completed};
    fb_emit_or_halt(LK_PMSG_STAGE_FB_READBACK, readback, sizeof(readback));
    {
        lk_u32 mismatch = 0, text_crc = 0, glyphs = 0;
        int verify_rc = lk_text8_verify_region(&text_console, 0, 4,
            &lk_m14_lines[0][0], LK_M14_LINE_STRIDE, LK_M14_LINE_COUNT, 0xFFFFFFFFu, 0xFF000000u,
            &mismatch, &text_crc, &glyphs);
        if (verify_rc) {
            lk_u64 refused[4] = {4, (lk_u32)verify_rc, target.frame_address, row_span};
            fb_emit_or_halt(LK_PMSG_STAGE_TEXT_REFUSED, refused, sizeof(refused));
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
            lk_terminal_fb_refused();
#endif
            return;
        }
        lk_u64 tr[4] = {text_crc, mismatch, glyphs, completed};
        fb_emit_or_halt(LK_PMSG_STAGE_TEXT_READBACK, tr, sizeof(tr));
#ifdef LK_M20F_QEMU_SELFTEST
        lk_keyauth_qemu_selftest();
#endif
#ifdef LK_M21B_GIC_HW
        lk_platform_gic_probe_run(tree);
#elif defined(LK_M21_GIC_PROBE)
        lk_platform_gic_probe_run(tree);
#elif defined(LK_M20L_WDT_SERVICE)
        if (lk_platform_keyprobe_run(tree) == 0)
            lk_platform_wdt_service_run(tree);
#elif defined(LK_M20H_KEYAUTH_WDT)
        if (lk_platform_keyprobe_run(tree) == 0)
            lk_platform_wdt_oneshot_run(tree);
#elif defined(LK_M20G_KEYPAD)
        lk_platform_keyprobe_run(tree);
#endif
#ifdef LK_M17_WDT_READONLY
        if (lk_platform_wdt_readonly_probe(tree)) {
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
            lk_terminal_wdt_probe_refused();
#endif
        }
#endif
#ifdef LK_M20D_ONESHOT
        lk_platform_wdt_oneshot_run(tree);
#endif
    }
#else
    volatile unsigned char *canvas = (volatile unsigned char *)(lk_uptr)target.frame_address;
    lk_u32 completed = 0;
    for (lk_u32 y = 0; y < pixels; ++y) {
        for (lk_u32 x = 0; x < pixels; ++x) {
            lk_u32 white = (((x / 8u) + (y / 8u)) & 1u) != 0;
            *(volatile lk_u32 *)(canvas + (lk_u64)y * target.pitch + (lk_u64)x * 4u) =
                white ? 0xFFFFFFFFu : 0xFF000000u;
            completed += 4u;
#ifdef LK_CHOPIN_QEMU_FB_FAULT
            if (y == 0 && x == 0) {
                *(volatile lk_u32 *)(lk_uptr)0 = 0;
            }
#endif
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    struct fb_write_info done = begin;
    done.completed_bytes = completed;
    fb_emit_or_halt(LK_PMSG_STAGE_FB_WRITE_DONE, &done, sizeof(done));
    lk_u64 readback[4] = {target.frame_address,
                          *(volatile lk_u32 *)(canvas),
                          *(volatile lk_u32 *)(canvas + address_span - 4u),
                          completed};
    fb_emit_or_halt(LK_PMSG_STAGE_FB_READBACK, readback, sizeof(readback));
#endif
}
#endif

static _Noreturn void main_continue(void);

static lk_u64 trace_phase(const char *name, lk_u64 start)
{
#ifdef LK_DEBUG
    lk_u64 now = lk_cpu_ticks();
    if (name) lk_debug_event(name, lk_cpu_ticks_to_us(now - start, counter_frequency));
    return now;
#else
    (void)name; (void)start;
    return 0;
#endif
}

static int in_ram(struct lk_memory_range range)
{
    for (lk_u32 i = 0; i < memory_map.bank_count; ++i)
        if (lk_memory_range_contains(&memory_map.banks[i], &range)) return 1;
    return 0;
}

static int overlaps_boot_data(struct lk_memory_range range,
                              const struct lk_memory_range *extra, lk_u32 count)
{
    if (!range.size || range.size > ~(lk_u64)0 - range.base) return 1;
    for (lk_u32 i = 0; i < count; ++i)
        if (extra[i].size > ~(lk_u64)0 - extra[i].base ||
            (range.base < extra[i].base + extra[i].size &&
             extra[i].base < range.base + range.size)) return 1;
    return 0;
}
#ifdef LK_DIAGNOSTIC_DISPLAY
static int native_present_needed;
static lk_u32 console_frames;

static void present_console(void *context)
{
    (void)context;
#if defined(__aarch64__) && defined(LK_XNU_BOOTSTRAP)
    /* A sparse bootstrap framebuffer retains its original normal-WB mapping.
     * LK itself enters M=C=0; only the temporary MMU-enabled XNU trace needs
     * cache cleaning. Never change its TTE to an incompatible memory type. */
    lk_u64 el,control,ctr;
    __asm__ volatile("mrs %0,CurrentEL":"=r"(el));
    if(el==4){
        __asm__ volatile("mrs %0,sctlr_el1":"=r"(control));
        if((control&5)==5){
            __asm__ volatile("mrs %0,ctr_el0":"=r"(ctr));
            lk_u64 line=4ULL<<((ctr>>16)&15);
            lk_u64 begin=framebuffer_console.framebuffer.base;
            lk_u64 end=begin+framebuffer_console.framebuffer.size;
            for(lk_u64 p=begin&~(line-1);p<end;p+=line)
                __asm__ volatile("dc cvac,%0"::"r"(p):"memory");
            __asm__ volatile("dsb sy":::"memory");
        }
    }
#endif
    if (!console_frames) lk_debug_event("display.first_frame.begin", lk_boot_status.stage);
    int status = lk_device_framebuffer_present();
    if (!status) {
        if (!console_frames) {
            first_frame_us = lk_cpu_ticks_to_us(lk_cpu_ticks() - boot_ticks, counter_frequency);
            lk_debug_event("display.first_frame.done", lk_boot_status.stage);
        }
        ++console_frames;
        return;
    }
    /* No sink recursion or repeated long waits if the panel stops responding.
     * RAM/pstore logging continues without further command-panel submissions.
     */
    lk_simplefb_set_present(&framebuffer_console, 0, 0);
    lk_boot_status.framebuffer_status = 4;
    lk_debug_event("display.present.status", (lk_u64)status);
    lk_log_write("YukinoXNU: live console refresh stopped; frame unconfirmed\n");
}
#endif

static _Noreturn void lk_halt(void)
{
    __asm__ volatile("dsb sy" ::: "memory");
    for (;;) {
        __asm__ volatile("wfe");
    }
}

#ifdef LK_MEMU_MIUIX
/* Local wrappers keep the function pointers in this translation unit and
 * avoid GOT entries in the PIE bootloader. */
static void render_miuix(const struct lk_memu *menu, void *context)
{
    lk_memu_render_miuix(menu, context);
}

static void render_idle(void *context)
{
    lk_memu_idle_miuix(context);
    LK_WATCHDOG_STEP();
}
#endif

static void inspect_fdt(lk_u64 address)
{
    lk_u64 phase_ticks = trace_phase(0, 0);
    lk_debug_event("fdt.address", address);
    lk_boot_status.fdt_status = 1;
    lk_boot_status.memory_status = 1;
    lk_boot_status.framebuffer_status = 0;
    if (!address || (address & 7) ||
        lk_fdt_open((const void *)(lk_uptr)address, LK_FDT_MAX_SIZE, &boot_tree)) {
        lk_puts("YukinoXNU: invalid bootloader FDT\n");
        LK_STAGE_REPORT(5, 0);
        return;
    }
    lk_boot_status.fdt_status = 0;
    lk_boot_status.fdt_size = boot_tree.total_size;
    if (!smp_result.requested) {
        struct lk_gic_runtime gic_cpus;
        if (!lk_gic_runtime_parse(&boot_tree, &gic_cpus) && gic_cpus.cpus)
            lk_smp_boot(gic_cpus.cpus, &smp_result);
    }
    lk_puts("YukinoXNU: bootloader FDT validated\n");
    LK_STAGE_REPORT(5, 1);
    struct lk_memory_range extra[8] = {
        {lk_boot_status.image_base, lk_boot_status.image_size},
        {address, boot_tree.total_size},
    };
    lk_u32 extra_count = 2, platform_count = 0;
    lk_u64 start = 0, end = 0;
    int start_status = lk_fdt_chosen_u64(&boot_tree, "linux,initrd-start", &start);
    int end_status = lk_fdt_chosen_u64(&boot_tree, "linux,initrd-end", &end);
    if (start_status != -2 || end_status != -2) {
        if (start_status || end_status || start >= end) {
            lk_puts("YukinoXNU: invalid initrd bounds; memory plan refused\n");
            return;
        }
        lk_boot_status.initrd_start = start;
        lk_boot_status.initrd_end = end;
        extra[extra_count++] = (struct lk_memory_range){start, end - start};
        lk_puts("YukinoXNU: initrd located (not loaded)\n");
    }
    struct lk_framebuffer framebuffer;
    int framebuffer_status = lk_device_framebuffer(&boot_tree, &framebuffer);
    lk_debug_event("framebuffer.metadata.status", (lk_u64)framebuffer_status);
    if (!framebuffer_status && lk_simplefb_validate(&framebuffer)) framebuffer_status = -1;
    if (!framebuffer_status) {
        if (overlaps_boot_data((struct lk_memory_range){framebuffer.base, framebuffer.size},
                                extra, extra_count)) framebuffer_status = -1;
        if (!framebuffer_status) {
            extra[extra_count++] = (struct lk_memory_range){framebuffer.base, framebuffer.size};
        }
    }
    if (lk_platform_reserved(&boot_tree, extra + extra_count, 8 - extra_count, &platform_count) ||
        platform_count > 8 - extra_count ||
        lk_device_memory_discover(&boot_tree, extra, extra_count + platform_count, &memory_map)) {
        lk_puts("YukinoXNU: unsupported or invalid memory description\n");
        LK_STAGE_REPORT(6, 0);
        return;
    }
    lk_boot_status.memory_status = 0;
    LK_STAGE_REPORT(6, 1);

#ifdef LK_DIAGNOSTIC_PMSG
    /* PMSG is independent of console: bind and emit even if the console
     * backend later refuses.  It is still after FDT + memory validation, so
     * the earliest externally observable stage remains P6. */
    struct lk_memory_range pmsg_range;
    int pmsg_status = lk_device_persistent_pmsg(&boot_tree, &pmsg_range);
    if (!pmsg_status && (!in_ram(pmsg_range) ||
        overlaps_boot_data(pmsg_range, extra, extra_count))) pmsg_status = -1;
    if (!pmsg_status) {
#if defined(LK_CHOPIN_MINIMAL) && defined(LK_CHOPIN_ENTRY_DIAGNOSTIC)
        const char *tag = lk_platform_build_tag();
        lk_u32 session = lk_platform_pmsg_session();
#else
        const char *tag = "chopin-formal";
        lk_u32 session = 0;
#endif
        pmsg_status = lk_pmsg_diag_bind((volatile void *)(lk_uptr)pmsg_range.base,
            (lk_u32)pmsg_range.size, tag, session);
    }
    minimal_pmsg_status = pmsg_status;
    if (!pmsg_status) {
        static const unsigned char p6_marker[] = {'P', '6'};
        (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_PSTORE, lk_cpu_ticks(), p6_marker, 2);
        lk_puts("YukinoXNU: pmsg backup diagnostic bound\n");
    } else {
        lk_puts("YukinoXNU: pmsg backup diagnostic refused status=");
        lk_puthex((lk_u64)(long)pmsg_status); lk_puts("\n");
    }
#ifdef LK_CHOPIN_ENTRY_CAPTURE
    if (!pmsg_status) {
        /* The .scratch record was captured before any C environment; this
         * write happens only after the PMSG header has been validated.  It
         * proves entry capture existed, not that PMSG was bound at entry. */
        (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_ENTRY, mt6893_entry_record.seed,
                                &mt6893_entry_record, 32);
        (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_EL, mt6893_entry_record.seed,
                                &mt6893_entry_record.x0, 32);
        struct { lk_u64 seed, stage, current_el, sctlr; } meta = {
            mt6893_entry_record.seed, mt6893_entry_record.stage,
            mt6893_entry_record.current_el, mt6893_entry_record.sctlr};
        (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_ENTRY, meta.seed, &meta, 32);
    }
#endif
#endif
    lk_debug_event("memory.planned", memory_map.total_ram);
    phase_ticks = trace_phase("boot.metadata_us", phase_ticks);
#ifdef LK_DIAGNOSTIC_RAMOOPS
    struct lk_memory_range persistent;
#ifdef LK_CHOPIN_MINIMAL_FB
    int minimal_console_policy_status = 0, minimal_console_range_status = 0;
    int minimal_console_attach_status = 0, minimal_console_prepare_status = -99;
    lk_u64 minimal_header_sig = 0, minimal_header_start = 0, minimal_header_size = 0;
#endif
    int persistent_status = lk_device_persistent_console(&boot_tree, &persistent);
#ifdef LK_CHOPIN_MINIMAL_FB
    minimal_console_policy_status = persistent_status;
#endif
    const char *persistent_stage = "profile";
    if (!persistent_status) {
        if (!in_ram(persistent)) { persistent_status = -1; persistent_stage = "RAM bounds"; }
        if (overlaps_boot_data(persistent, extra, extra_count)) {
            persistent_status = -1; persistent_stage = "overlap";
        }
#ifdef LK_CHOPIN_MINIMAL_FB
        minimal_console_range_status = persistent_status;
#endif
        if (!persistent_status) {
            persistent_stage = "bind";
            persistent_status = lk_log_persist_attach(
                (volatile void *)(lk_uptr)persistent.base, (lk_u32)persistent.size);
#ifdef LK_CHOPIN_MINIMAL_FB
            minimal_console_attach_status = persistent_status;
#endif
            if (!persistent_status) LK_PERSIST_MARKER();
            if (persistent_status) {
                volatile void *mapping = (volatile void *)(lk_uptr)persistent.base;
                struct lk_pstore_header header;
                if (!lk_pstore_console_read_header(mapping, (lk_u32)persistent.size, &header)) {
                    lk_puts("YukinoXNU: ramoops header sig="); lk_puthex(header.signature);
                    lk_puts(" start="); lk_puthex(header.start);
                    lk_puts(" size="); lk_puthex(header.size); lk_puts("\n");
                    if (!lk_pstore_console_prepare_empty(mapping, (lk_u32)persistent.size)) {
                        persistent_status = lk_log_persist_attach(mapping, (lk_u32)persistent.size);
#ifdef LK_CHOPIN_MINIMAL_FB
                        minimal_console_prepare_status = persistent_status;
#endif
                        if (!persistent_status) lk_puts("YukinoXNU: initialized empty corot ramoops header\n");
                    }
                }
            }
        }
    }
    if (persistent_status) {
        lk_puts("YukinoXNU: persistent console refused at "); lk_puts(persistent_stage);
        lk_puts(" status="); lk_puthex((lk_u64)persistent_status); lk_puts("\n");
        LK_STAGE_REPORT(7, 0);
    } else {
        LK_PERSIST_MARKER();
        LK_STAGE_REPORT(7, 1);
        lk_puts("YukinoXNU: corot ramoops diagnostic v1 attached\n");
    }
    lk_debug_event("pstore.status", (lk_u64)persistent_status);
#ifdef LK_CHOPIN_MINIMAL_FB
    {
        lk_u64 fields[4] = {
            ((lk_u64)(lk_u32)minimal_console_policy_status << 32) | (lk_u32)minimal_console_range_status,
            ((lk_u64)(lk_u32)minimal_console_attach_status << 32) | (lk_u32)minimal_console_prepare_status,
            ((lk_u64)(lk_u32)minimal_header_sig << 32) | (lk_u32)minimal_header_start,
            ((lk_u64)(lk_u32)minimal_header_size << 32) | (lk_u32)persistent_status,
        };
        (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_CONSOLE_STATUS, lk_cpu_ticks(), fields, sizeof(fields));
    }
#endif
#endif
#ifdef LK_CHOPIN_MINIMAL_FB
    minimal_fb_probe_draw(&boot_tree, &persistent, &pmsg_range, extra, extra_count);
#endif
#ifdef LK_DIAGNOSTIC_WATCHDOG
    lk_platform_watchdog_diagnostic(&boot_tree);
    LK_STAGE_REPORT(9, 1);
#endif
#ifdef LK_DIAGNOSTIC_DISPLAY
    if (framebuffer_status == -2) {
        lk_debug_event("display.handoff.begin", 0);
        framebuffer_status = lk_device_framebuffer_handoff(&boot_tree, &framebuffer);
        lk_debug_event("display.handoff.status", (lk_u64)framebuffer_status);
        if (!framebuffer_status && lk_simplefb_validate(&framebuffer)) framebuffer_status = -1;
        if (!framebuffer_status) {
            if (overlaps_boot_data((struct lk_memory_range){framebuffer.base, framebuffer.size},
                                    extra, extra_count)) framebuffer_status = -1;
            if (!framebuffer_status) {
                /* Native scanout is discovered after the initial memory plan.
                 * Exclude its entire canvas before any XNU allocation. */
                if (lk_memory_add_range(memory_map.reserved, &memory_map.reserved_count,
                        LK_MEMORY_MAX_RESERVED, framebuffer.base, framebuffer.size) ||
                    lk_memory_finalize(&memory_map)) {
                    lk_boot_status.memory_status = 1;
                    lk_puts("YukinoXNU: framebuffer reservation failed; XNU loading disabled\n");
                }
                native_present_needed = 1;
            }
        }
    }
#endif
    LK_STAGE_REPORT(8, !framebuffer_status);
    phase_ticks = trace_phase("boot.platform_us", phase_ticks);
    if (!framebuffer_status) {
        lk_u32 scale = LK_FONT_DEFAULT_SCALE;
        if (!in_ram((struct lk_memory_range){framebuffer.base, framebuffer.size}) ||
            lk_simplefb_bind(&framebuffer_console, &framebuffer,
                (void *)(lk_uptr)framebuffer.base, framebuffer.size, scale)) {
            framebuffer_status = -1;
        } else {
            (void)lk_simplefb_set_glyph_cache(&framebuffer_console, &glyph_cache);
#ifdef LK_DIAGNOSTIC_DISPLAY
            if (native_present_needed)
                lk_simplefb_set_present(&framebuffer_console, present_console, 0);
#endif
            if (counter_frequency) lk_simplefb_set_clock(&framebuffer_console, lk_cpu_ticks);
            lk_debug_event("framebuffer.first_row.begin", framebuffer.base);
            lk_simplefb_begin(&framebuffer_console);
            framebuffer_status = lk_log_attach(lk_simplefb_puts, &framebuffer_console);
            lk_simplefb_flush(&framebuffer_console);
            lk_debug_event("framebuffer.background.complete", !framebuffer_console.clear_from);
        }
    }
    if (lk_boot_status.framebuffer_status != 4)
        lk_boot_status.framebuffer_status = !framebuffer_status ? 1 : framebuffer_status == -2 ? 2 : 3;
    (void)trace_phase("boot.replay_us", phase_ticks);
    if (!framebuffer_status) {
        lk_puts("YukinoXNU: simplefb console attached\n");
        LK_DISPLAY_BANNER();
    }
    else if (framebuffer_status == -2) lk_puts("YukinoXNU: no simple-framebuffer description; screen log unavailable\n");
    else lk_puts("YukinoXNU: framebuffer description refused\n");
#if defined(LK_CHOPIN_NATIVE_XNU) && !defined(LK_CHOPIN_QEMU_AFFINITY)
    if (smp_secondaries_off()) { lk_puts("YukinoXNU: CPU ownership check refused\n"); lk_halt(); }
    lk_puts("YukinoXNU: secondaries OFF, single-core ownership verified\n");
    lk_debug_event("smp.single_core_off", 1);
#endif
    lk_boot_status.ram_bytes = memory_map.total_ram;
    lk_boot_status.usable_bytes = memory_map.total_usable;
    lk_boot_status.reserved_ranges = memory_map.reserved_count;
    lk_boot_status.dynamic_requests = memory_map.dynamic_count;
}

__attribute__((unused)) static void report_hardware(void)
{
    const struct lk_hardware_info info = hardware;
    if (!info.cpu_status) {
        lk_puts("YukinoXNU: CPU cores (DSU)="); lk_putdec(info.cores);
        lk_puts(" PEs="); lk_putdec(info.pes);
        lk_puts("\n");
    } else lk_puts("YukinoXNU: CPU cores (hardware)=unknown\n");
    if (!info.dram_status) {
        lk_puts("YukinoXNU: physical RAM (EMI)="); lk_putdec(info.dram.bytes / (1024 * 1024));
        lk_puts(" MiB controllers="); lk_putdec(info.dram.controllers);
        lk_puts(" channels="); lk_putdec(info.dram.channels);
        lk_puts(" max_ranks="); lk_putdec(info.dram.ranks); lk_puts("\n");
    } else lk_puts("YukinoXNU: physical RAM (hardware)=unknown\n");
    lk_debug_event("hardware.cpu.status", (lk_u64)info.cpu_status);
    lk_debug_event("hardware.dram.status", (lk_u64)info.dram_status);
}

_Noreturn void lk_main(lk_u64 x0, lk_u64 x1, lk_u64 x2, lk_u64 x3,
                      lk_u64 exception_level, lk_u64 sctlr)
{
    lk_log_init();
    lk_puts("YukinoXNU Booted\n");
    lk_cpu_enable_icache(exception_level);
    counter_frequency = lk_cpu_counter_frequency();
    boot_ticks = lk_cpu_ticks();
    lk_puts("YukinoXNU: platform=" LK_SOC_VENDOR " name=" LK_SOC_NAME "\n");
    lk_debug_event("entry.el", exception_level);
    lk_boot_status.magic = 0x4c4b424f4f543031ULL;
    lk_boot_status.stage = LK_STAGE_ENTERED;
    lk_boot_status.args[0] = x0;
    lk_boot_status.args[1] = x1;
    lk_boot_status.args[2] = x2;
    lk_boot_status.args[3] = x3;
    lk_boot_status.exception_level = exception_level;
    lk_boot_status.sctlr = sctlr;
    lk_boot_status.image_base = (lk_uptr)__image_start;
    lk_boot_status.image_size = (lk_uptr)__image_end - (lk_uptr)__image_start;
    lk_cpu_log_info("entry");
#ifndef LK_CHOPIN_MINIMAL
    lk_hardware_probe(&hardware);
    if (hardware.cpu_status || !hardware.pes) {
        struct lk_gic_runtime gic_fallback;
        if (!lk_gic_runtime_parse(&boot_tree, &gic_fallback) && gic_fallback.cpus) {
            hardware.cores = hardware.pes = gic_fallback.cpus;
            hardware.cpu_status = 0;
        }
    }
    lk_u64 smp_ticks = trace_phase(0, 0);
#if defined(LK_CHOPIN_NATIVE_XNU) && !defined(LK_CHOPIN_QEMU_AFFINITY)
    /* Official single-core XNU first-boot contract: no CPU_ON is issued.
     * Secondary CPUs remain in the firmware-owned OFF state; ownership is
     * never taken and therefore never silently released. */
    smp_result = (struct lk_smp_result){0};
#else
    lk_smp_boot(hardware.cpu_status ? 0 : hardware.pes, &smp_result);
#endif
    (void)trace_phase("boot.smp_us", smp_ticks);
    if (smp_result.requested && lk_smp_handoff(&smp_result, main_continue))
        lk_puts("YukinoXNU: main CPU handoff refused; keeping entry CPU\n");
#endif
    main_continue();
}


#if defined(LK_CHOPIN_NATIVE_XNU) && !defined(LK_CHOPIN_QEMU_AFFINITY)
static int smp_secondaries_off(void)
{
    struct lk_smp_config config = {0};
    if (!hardware.pes || lk_platform_smp_config(hardware.pes, &config) ||
        !config.count || config.count > LK_SMP_MAX_CPUS) return -1;
    lk_u64 current;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(current));
    current &= LK_MPIDR_AFFINITY_MASK;
    for (lk_u32 i = 0; i < config.count; ++i) {
        if (config.affinity[i] == current) continue;
        lk_u64 state = lk_psci_call(config.conduit, 0xc4000004ULL,
                                    config.affinity[i], 0, 0);
        if (state != 1) {
            lk_puts("YukinoXNU: secondary not OFF affinity=");
            lk_puthex(config.affinity[i]); lk_puts(" state=");
            lk_putdec(state); lk_puts("\n");
            return -1;
        }
    }
    return 0;
}
#endif

static _Noreturn void main_continue(void)
{
    lk_u64 exception_level = lk_boot_status.exception_level;
    lk_u64 runtime_sctlr = lk_cpu_enable_icache(exception_level);
    lk_cpu_log_info("main");
    /* Discover exclusions before allocating any XNU RAM. */
    inspect_fdt(lk_boot_status.args[0]);
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
    if (lk_boot_status.fdt_status || lk_boot_status.memory_status)
        lk_terminal_fdt_or_memory_failed();
#endif
#ifdef LK_CHOPIN_MINIMAL
    lk_platform_pmsg_replay(lk_boot_status.args[0], !lk_boot_status.fdt_status,
                            !lk_boot_status.memory_status, lk_log_persist_ready(),
                            minimal_pmsg_status == 0);
    lk_platform_minimal_finish();
#endif
    /* Console ownership and first paint precede optional CPU reporting. */
    lk_puts(exception_level == 2 ? "YukinoXNU: entered at EL2\n" : "YukinoXNU: entered at EL1\n");
    lk_puts((runtime_sctlr & (1U << 12)) ? "YukinoXNU: cache I=on" : "YukinoXNU: cache I=off");
    lk_puts((runtime_sctlr & 4) ? " D=on" : " D=off");
    lk_puts((runtime_sctlr & 1) ? " MMU=on\n" : " MMU=off\n");
    lk_debug_event("cpu.runtime_sctlr", runtime_sctlr);
#ifndef LK_CHOPIN_MINIMAL
    report_hardware();
    if (smp_result.requested) lk_smp_report(&smp_result);
#endif
#ifdef LK_PLATFORM_SECURE_RNG
    struct lk_secure_rng_config firmware_rng;
    if (lk_platform_secure_rng_config(&boot_tree, &firmware_rng) ||
        lk_secure_rng_configure(&firmware_rng))
        lk_puts("YukinoXNU: firmware entropy unavailable\n");
#endif
#ifdef LK_DIAGNOSTIC_RNG
    struct lk_secure_rng_config rng_cfg;
    struct lk_secure_rng_report rng_result;
    lk_puts("YukinoXNU: firmware RNG probe starting\n");
    if (lk_platform_secure_rng_config(&boot_tree, &rng_cfg)) {
        lk_puts("YukinoXNU: firmware RNG probe REFUSED: FDT protocol mismatch\n");
    } else {
        int rng_status = lk_secure_rng_probe(&rng_cfg, &rng_result);
        lk_puts(rng_status ? "YukinoXNU: firmware RNG probe FAIL stage=" : "YukinoXNU: firmware RNG probe PASS stage=");
        lk_putdec(rng_result.stage); lk_puts(" bytes="); lk_putdec(rng_result.bytes);
        lk_puts(" calls="); lk_putdec(rng_result.calls);
        if (rng_result.error) { lk_puts(" status="); lk_puthex(rng_result.error); }
        lk_puts("\n");
    }
#endif
#ifdef LK_DIAGNOSTIC_IRQ
    struct lk_xnu_profile irq_profile = {0};
    struct lk_xnu_io irq_io;
    struct lk_gic_test irq_result;
    lk_platform_xnu_profile(&irq_profile);
    lk_puts("YukinoXNU: Group1 virtual timer IRQ test starting\n");
    if (!irq_profile.resources || irq_profile.resources(&boot_tree, &irq_io)) {
        lk_puts("YukinoXNU: IRQ test refused: platform resources unavailable\n");
    } else {
        int irq_status = lk_gic_timer_test(irq_io.gicd, irq_io.gicr, LK_VIRTUAL_TIMER_IRQ, &irq_result);
        lk_puts(irq_status == -2 ? "YukinoXNU: IRQ test REFUSED stage=" :
                irq_status ? "YukinoXNU: IRQ test FAIL stage=" : "YukinoXNU: IRQ test PASS stage=");
        lk_putdec(irq_result.stage); lk_puts(" intid="); lk_putdec(irq_result.intid);
        lk_puts(" gicr="); lk_puthex(irq_result.redistributor);
        lk_puts(" elapsed_us="); lk_putdec(irq_result.elapsed_us);
        lk_puts(" counter_hz="); lk_putdec(irq_result.frequency);
        lk_puts(" gicd_ctlr="); lk_puthex(irq_result.distributor); lk_puts("\n");
        if (irq_status) {
            lk_puts("YukinoXNU: IRQ detail="); lk_putdec(irq_result.detail);
            lk_puts(" group="); lk_puthex(irq_result.group);
            lk_puts(" priority="); lk_puthex(irq_result.priority);
            lk_puts(" config="); lk_puthex(irq_result.config);
            lk_puts(" enabled="); lk_puthex(irq_result.enabled);
            lk_puts(" pmr="); lk_puthex(irq_result.pmr); lk_puts("\n");
        }
        unsigned char irq_seed[LK_ENTROPY_SEED_SIZE];
        lk_u64 granules;
        __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(granules));
        lk_puts("YukinoXNU: XNU preflight MMFR0="); lk_puthex(granules);
        lk_puts(lk_entropy_seed(irq_seed) ? " hardware_entropy=unavailable\n" : " hardware_entropy=ready\n");
        lk_entropy_clear(irq_seed);
    }
#endif
    lk_boot_status.stage = LK_STAGE_PREPARING_XNU;
    if (lk_boot_status.memory_status) {
        xnu_boot = (struct lk_xnu_boot){.status = LK_XNU_NO_MEMORY,
            .unavailable = "Boot memory ownership unavailable"};
    } else {
        struct lk_memory_range initrd = {lk_boot_status.initrd_start,
            lk_boot_status.initrd_end - lk_boot_status.initrd_start};
        struct lk_memory_range source = lk_xnu_embedded_payload();
        int embedded = source.size != 0;
        if (!embedded) source = initrd;
        lk_puts(embedded ? "YukinoXNU: XNU source=embedded bytes=" : "YukinoXNU: XNU source=initrd bytes=");
        lk_putdec(source.size); lk_puts("\n");
#ifdef LK_DEBUG
        lk_puts("YukinoXNU: bootloader initrd bytes="); lk_putdec(initrd.size);
        /* Only inspect an eight-byte prefix inside an actual RAM bank.
         * This is format evidence, never an unbounded dump or a magic scan. */
        for (lk_u32 i = 0; i < memory_map.bank_count && initrd.size >= 8; ++i) {
            if (!lk_memory_range_contains(&memory_map.banks[i], &initrd)) continue;
            lk_u32 low, high;
            if (!lk_probe_read32((const volatile lk_u32 *)(lk_uptr)initrd.base, &low) &&
                !lk_probe_read32((const volatile lk_u32 *)(lk_uptr)(initrd.base + 4), &high)) {
                lk_puts(" head_le="); lk_puthex(((lk_u64)high << 32) | low);
            }
            break;
        }
        lk_puts("\n");
#endif
        unsigned char seed[LK_ENTROPY_SEED_SIZE];
        int seed_status = source.size ? lk_entropy_seed(seed) : -1;
#if defined(LK_XNU_BOOTSTRAP) && defined(LK_DEBUG)
        const struct lk_xnu_trace_config trace = {
            .callback = (lk_uptr)xnu_early_trace,
            .code = {(lk_uptr)__image_start, (lk_uptr)__core_end - (lk_uptr)__image_start},
            .framebuffer = {framebuffer_console.framebuffer.base, framebuffer_console.framebuffer.size},
        };
#endif
#if defined(LK_CHOPIN_NATIVE_XNU) && !defined(LK_CHOPIN_QEMU_AFFINITY)
        extern int lk_platform_wdt_handoff(const struct lk_fdt *);
        if (source.size) {
            int wdt = lk_platform_wdt_handoff(&boot_tree);
            if (wdt) { lk_puts("YukinoXNU: WDT handoff refused\n"); lk_halt(); }
            lk_puts("YukinoXNU: WDT disabled with readback; ownership released\n");
        }
#endif
        const struct lk_xnu_environment env = {
            .actual_ram = hardware.dram_status ? memory_map.total_ram : hardware.dram.bytes,
#ifdef LK_XNU_ROOT_PARTITION
            .root_partition=LK_XNU_ROOT_PARTITION,
#endif
#ifdef LK_DISPLAY_DPI
            .display_dpi=LK_DISPLAY_DPI,
#endif
            .boot_affinity = lk_xnu_arch_affinity(), .smp = &smp_result,
            .counter_frequency = counter_frequency, .tree = &boot_tree,
            .random_seed = seed_status ? 0 : seed,
            .framebuffer = lk_boot_status.framebuffer_status == 1 ? &framebuffer_console.framebuffer : 0,
#if defined(LK_XNU_BOOTSTRAP) && defined(LK_DEBUG)
            .trace = &trace,
#endif
        };
        lk_xnu_prepare(&memory_map, source, &env, &xnu_boot);
        lk_entropy_clear(seed);
    }
    lk_boot_status.candidate_base = xnu_boot.physical_base;
    lk_boot_status.candidate_size = xnu_boot.size;
    lk_boot_status.usable_bytes = memory_map.total_usable;
    lk_boot_status.reserved_ranges = memory_map.reserved_count;
    lk_debug_event("xnu.prepare.status", (lk_u64)xnu_boot.status);
#ifdef LK_DIAGNOSTIC_DISPLAY
    if (native_present_needed) {
        lk_simplefb_flush(&framebuffer_console);
        lk_debug_event("display.console.frames", console_frames);
    }
#endif
    if ((lk_boot_status.framebuffer_status == 1 || lk_boot_status.framebuffer_status == 4) && counter_frequency) {
        /* Snapshot before reporting: these extra output lines are not included. */
        struct lk_fb_stats stats = framebuffer_console.stats;
        lk_u64 elapsed = lk_cpu_ticks_to_us(lk_cpu_ticks() - boot_ticks, counter_frequency);
        lk_puts("YukinoXNU: console us: draw="); lk_putdec(lk_cpu_ticks_to_us(stats.render_ticks, counter_frequency));
        lk_puts(" clear="); lk_putdec(lk_cpu_ticks_to_us(stats.clear_ticks, counter_frequency));
        lk_puts(" scroll="); lk_putdec(lk_cpu_ticks_to_us(stats.scroll_ticks, counter_frequency));
        lk_puts(" present="); lk_putdec(lk_cpu_ticks_to_us(stats.present_ticks, counter_frequency));
        lk_puts("\nYukinoXNU: console submits="); lk_putdec(stats.present_calls);
        lk_puts(" first_frame_us=");
        if (first_frame_us) lk_putdec(first_frame_us); else lk_puts("unobserved");
        lk_puts(" startup_us="); lk_putdec(elapsed); lk_puts("\n");
        lk_debug_event("console.counter_hz", counter_frequency);
    }
#ifdef LK_DEBUG
    int pstore_status = lk_pstore_console_check(lk_log_record.text, lk_log_record.length);
    lk_debug_event("pstore.readback.status", (lk_u64)pstore_status);
    /* Redundant recovery frames are for corruption/faults, not every boot. */
    if (pstore_status == -2) lk_log_debug_snapshot();
#endif
    boot_entry = (struct lk_memu_entry){.name =
#ifdef LK_XNU_BOOTSTRAP
        "XNU (native SMP)",
#else
        "XNU",
#endif
        .unavailable = xnu_boot.unavailable,
                                       .boot = lk_xnu_enter, .context = &xnu_boot};
    if (lk_memu_open(&boot_menu, &boot_entry, 1)) lk_halt();
#ifdef LK_MEMU_MIUIX
    if (framebuffer_console.pixels) {
        boot_menu.render = render_miuix;
        boot_menu.render_context = &framebuffer_console;
        boot_menu.idle = render_idle;
        boot_menu.idle_context = &framebuffer_console;
    }
#endif
    lk_boot_status.stage = LK_STAGE_MENU;
    lk_debug_event("menu.stage", lk_boot_status.stage);
    LK_WATCHDOG_STEP();
    LK_STAGE_REPORT(10, 1);
    lk_memu_run(&boot_menu);
}
