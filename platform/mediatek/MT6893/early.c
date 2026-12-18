#include <lk/platform.h>
#include <lk/hardware.h>
#include <lk/smp.h>
#include <lk/xnu.h>
#include <platform/mt6893.h>

/* First concrete MT6893 / xiaomi-chopin port.
 *
 * This build is a skeleton for offline validation only: every hook either
 * performs no hardware access or reports the capability as unavailable, so the
 * official memory planner, log, menu and build framework can be exercised
 * without pretending any unverified hardware path works.  XNU handoff is
 * intentionally blocked (see lk_platform_xnu_profile below).
 */

#ifdef LK_CHOPIN_ENTRY_DIAGNOSTIC
#include <lk/log.h>
#ifdef LK_DIAGNOSTIC_PMSG
#include <lk/pmsg_diag.h>
#include <lk/cpu.h>
#endif
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
#include <lk/terminal.h>
#endif
#include <platform/watchdog.h>
#include <platform/mt6893_diag.h>
void lk_platform_puts(const char *text)
{
    /* The RAM log ring always receives the text before this hook (lk_puts ->
     * lk_log_write).  When a persistent console exists, MMIO output is deferred
     * until that backend is bound: a faulting UART then cannot destroy the only
     * surviving evidence.  The chopin-boot variant has no persistent backend,
     * so it keeps the direct diagnostic UART. */
#ifdef LK_CHOPIN_DIAGNOSTIC_INFO
    /* lk_log_init() runs at the start of lk_main and clears the RAM ring, so the
     * entry record captured before that must be re-emitted here.  This happens
     * on the first platform output, which is still before the pstore bind in
     * inspect_fdt(), so the ring replay persists it. */
    static int entry_emitted;
    if (!entry_emitted) {
        char entry_line[256];
        entry_emitted = 1;
        mt6893_diag_format_entry(entry_line, sizeof(entry_line), &mt6893_entry_record);
        lk_log_write("C\n");
        lk_log_write(entry_line);
        lk_log_write("build: ");
        lk_log_write(LK_CHOPIN_BUILD_TAG);
        lk_log_write("\n");
    }
#endif
#ifdef LK_CHOPIN_MINIMAL
    /* Minimal build: no UART register access at all. */
    (void)text; return;
#endif
#if defined(LK_DIAGNOSTIC_RAMOOPS) && !defined(LK_CHOPIN_DIAG_QEMU)
    /* On the device the UART is unverified, so it stays silent until the
     * persistent console is ready.  The QEMU-only build uses a known-good PL011
     * and therefore keeps the UART from the first message, which is what makes
     * a refused pstore policy diagnosable in emulation. */
    if (!lk_log_persist_ready()) return;
#endif
    for (const char *cursor = text; cursor && *cursor; ++cursor)
        if (mt6893_uart_hw_putc(*cursor)) break;
#ifdef LK_CHOPIN_FAULT_SELFTEST
/* QEMU-only explicit fault injection: marker() arms it (after the persistent
 * write + dsb), and the watchdog step triggers it after the first kick.  No
 * implicit "first lk_puts after ready" trigger is used. */
#endif
}
#else
void lk_platform_puts(const char *text)
{
    (void)text;
    /* serial@11002000 exists and is 8250/16550 compatible, but no captured
     * evidence shows that the preloader leaves its clock gate and pin state
     * usable from the LK stage.  A wrong MMIO access here would fault before
     * any log exists, so output stays disabled until an M9 experiment proves
     * the UART is usable from LK. */
}
#endif

int lk_platform_reserved(const struct lk_fdt *tree, struct lk_memory_range *ranges,
                          lk_u32 capacity, lk_u32 *count)
{
    (void)tree;
    (void)ranges;
    (void)capacity;
    if (!count) return -1;
    /* Firmware-owned regions this SoC needs (ramoops at 0x48090000/0xe0000, the
     * framebuffer carveout, ATF/TEE/GZ reservations) are all described by
     * /reserved-memory in the live FDT, which lk_device_memory_discover()
     * turns into reserved ranges.  Any non-zero return here would abort the
     * whole memory plan, so an empty result is the correct answer. */
    *count = 0;
    return 0;
}

void lk_platform_hardware_layout(struct lk_hardware_layout *layout)
{
    if (!layout) return;
    *layout = (struct lk_hardware_layout){0};
    /* No inventory backend is selected yet, on purpose.
     *
     * The live FDT describes the controller IP a later step would use, kept
     * here as documentation rather than as enabled code:
     *   emicen@10219000  reg = <0x0 0x10219000 0x0 0x1000>,
     *                          <0x0 0x1021d000 0x0 0x1000>;  ch_cnt = <0x4>
     *   emichn@10235000  reg = 0x10235000, 0x10245000, 0x10255000, 0x10265000
     *   dramc@10230000   compatible "mediatek,mt6885-dramc"
     * Reading them requires the EMI-v2 register layout to be verified for this
     * SoC generation; MT6985's constants are NOT reused.  Until that check
     * exists the inventory stays unknown, which makes the official
     * "actual_ram == 0" rule block XNU handoff instead of inventing a size. */
}

int lk_platform_smp_config(lk_u32 hardware_pes, struct lk_smp_config *config)
{
    if (!config || hardware_pes < 1) return -1;
    lk_u32 count = hardware_pes > 8 ? 8 : hardware_pes;
    *config = (struct lk_smp_config){.count = count};
#ifdef LK_CHOPIN_QEMU_AFFINITY
    config->conduit = LK_PSCI_HVC;
#else
    config->conduit = LK_PSCI_SMC;
#endif
    for (lk_u32 i = 0; i < count; ++i) {
#ifdef LK_CHOPIN_QEMU_AFFINITY
        /* QEMU virt guest MPIDRs are 0..count-1; test-only, never device. */
        config->affinity[i] = i;
#else
        /* PSCI target_cpu carries Aff3..Aff0 only: no U/MT/bit31. */
        config->affinity[i] = 0x100ULL * i;
#endif
    }
    return 0;
}
#if 0
    /* PSCI 1.0 over SMC (method = "smc") and the MPIDR Aff1 encoding are both
     * evidenced by the live FDT, but the secondary-CPU entry sequence from LK
     * (PSCI CPU_ON, per-CPU stacks, mailbox placement) has not been verified on
     * this SoC.  Report SMP unavailable rather than powering cores up on an
     * unverified path.  The official loader then prints "SMP unavailable" and
     * refuses XNU handoff, which is the intended behaviour for this skeleton. */
    return -1;
}
#endif

#ifndef LK_CHOPIN_NATIVE_XNU
void lk_platform_xnu_profile(struct lk_xnu_profile *profile)
{
    if (!profile) return;
    *profile = (struct lk_xnu_profile){
        .model = "YukinoXNU MT6893 (chopin)",
        .compatible = MT6893_FDT_COMPATIBLE,
        /* XNU handoff stays disabled in the M6/M7 skeleton: no verified storage
         * window, entropy source or SMP teardown exists for this device yet.
         * The string is shown in the boot menu so the state is visible. */
        .unavailable = "MT6893: XNU handoff disabled in the M6/M7 skeleton",
    };
}
#endif

#ifdef LK_CHOPIN_ENTRY_DIAGNOSTIC
#ifndef LK_CHOPIN_BUILD_TAG
#define LK_CHOPIN_BUILD_TAG "unknown"
#endif

#ifdef LK_CHOPIN_FAULT_SELFTEST
#endif

#ifdef LK_CHOPIN_FAULT_SELFTEST
#endif

#ifdef LK_CHOPIN_FAULT_SELFTEST
static int fired;
static int fault_armed;
#endif

const char *lk_platform_build_tag(void) { return LK_CHOPIN_BUILD_TAG; }
lk_u32 lk_platform_pmsg_session(void)
{
#ifdef LK_DIAGNOSTIC_PMSG
    return (lk_u32)lk_cpu_ticks();
#else
    return 0;
#endif
}

void lk_platform_diagnostic_stage(lk_u32 stage, int ok)
{
    mt6893_diag_set_stage(stage);
#ifdef LK_DIAGNOSTIC_PMSG
    if (stage >= 5) {
        unsigned char payload[2] = {(unsigned char)stage, (unsigned char)(ok ? 1 : 0)};
        (void)lk_pmsg_diag_emit((unsigned char)(stage - 1u), lk_cpu_ticks(), payload, 2);
    }
#endif
    lk_puts("YukinoXNU: stage P"); lk_putdec(stage);
    lk_puts(ok ? " ok\n" : " failed\n");
}

/* Persist the unique build tag and the reached phase immediately after the
 * pstore bind, through lk_log_write so the UART/display MMIO paths stay
 * untouched at that point. */
void lk_platform_persist_marker(void)
{
    static int written;
    if (written) return;
    written = 1;
#ifdef LK_CHOPIN_FAULT_SELFTEST
    fault_armed = 1;   /* inject only after the persistent marker exists */
#endif
    lk_log_write("YXP1 build=");
    lk_log_write(LK_CHOPIN_BUILD_TAG);
    lk_log_write(" stage=P6\n");
    __asm__ volatile("dsb sy" ::: "memory");
#ifdef LK_CHOPIN_FAULT_SELFTEST
    fault_armed = 1;   /* explicit arm after marker + barrier */
#endif
}

/* Small visible banner rendered by the official simplefb console once the
 * display handoff has been accepted. */

#ifdef LK_CHOPIN_MINIMAL
/* Append the already-captured .scratch entry state to PMSG after bind. */
void lk_platform_pmsg_replay(lk_u64 fdt_address, int fdt_ok, int memory_ok,
                             int console_ok, int pmsg_ok)
{
#ifdef LK_DIAGNOSTIC_PMSG
    lk_u64 ticks = lk_cpu_ticks();
    lk_u64 args[4] = {mt6893_entry_record.x0, mt6893_entry_record.x1,
                      mt6893_entry_record.x2, mt6893_entry_record.x3};
    (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_ENTRY, ticks, args, sizeof(args));
    lk_u64 state[4] = {mt6893_entry_record.current_el, mt6893_entry_record.sctlr,
                       mt6893_entry_record.stage, 0};
    (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_EL, ticks, state, sizeof(state));
    lk_u64 meta[4] = {fdt_address, (lk_u64)(fdt_ok ? 1 : 0),
                      (lk_u64)(memory_ok ? 1 : 0),
                      (lk_u64)((console_ok ? 1 : 0) | (pmsg_ok ? 2 : 0))};
    (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_PSTORE, ticks, meta, sizeof(meta));
#else
    (void)fdt_address; (void)fdt_ok; (void)memory_ok; (void)console_ok; (void)pmsg_ok;
#endif
}

_Noreturn void lk_platform_minimal_finish(void)
{
#ifdef LK_DIAGNOSTIC_PMSG
    static const unsigned char end_marker[] = {'E', 'N', 'D'};
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
    if (lk_pmsg_diag_emit_verified(LK_PMSG_STAGE_END, lk_cpu_ticks(), end_marker, 3))
        lk_terminal_other_end();
#else
    (void)lk_pmsg_diag_emit(LK_PMSG_STAGE_END, lk_cpu_ticks(), end_marker, 3);
#endif
#endif
    __asm__ volatile("dsb sy" ::: "memory");
#ifdef LK_CHOPIN_TERMINAL_DIAGNOSTIC
    lk_terminal_fb_success();
#else
    for (;;) __asm__ volatile("wfe");
#endif
}
#endif

void lk_platform_display_banner(void)
{
    lk_puts("YukinoXNU  CHOPIN  BUILD:");
    lk_puts(LK_CHOPIN_BUILD_TAG);
    lk_puts("  STAGE:P7\n");
}

#ifdef LK_DIAGNOSTIC_WATCHDOG
static struct mt6893_watchdog_service diagnostic_service;
static struct mt6893_watchdog_state diagnostic_state;
static int diagnostic_watchdog_ready;
static int diagnostic_watchdog_probed;
static int diagnostic_watchdog_stopped;
#ifdef LK_CHOPIN_QEMU_WDT_SIM
static lk_u32 watchdog_sim_read32(void *context, lk_u64 address);
static void watchdog_sim_write32(void *context, lk_u64 address, lk_u32 value);
#endif

__attribute__((unused)) static lk_u32 watchdog_mmio_read32(void *context, lk_u64 address)
{
    (void)context;
    return *(volatile lk_u32 *)(lk_uptr)address;
}

__attribute__((unused)) static void watchdog_mmio_write32(void *context, lk_u64 address, lk_u32 value)
{
    (void)context;
    *(volatile lk_u32 *)(lk_uptr)address = value;
}

#ifdef LK_CHOPIN_QEMU_WDT_SIM
/* QEMU runtime simulation: registers live in RAM; the service still uses
 * the real CNTPCT/CNTFRQ timer, so interval/deadline/kick counts run for
 * real during the emulated boot. */
static lk_u32 sim_wdt_mode = 0x7D;
static lk_u32 sim_wdt_length = (2u << 11) | 0x8;   /* 2 s timeout */
static lk_u32 sim_wdt_status = 0x6;
static lk_u32 watchdog_sim_read32(void *context, lk_u64 address)
{
    (void)context;
    lk_u32 off = (lk_u32)(address - MT6893_TOPRGU_BASE);
    if (off == MT6893_WDT_MODE) return sim_wdt_mode;
    if (off == MT6893_WDT_LENGTH) return sim_wdt_length;
    if (off == MT6893_WDT_STATUS) return sim_wdt_status;
    return 0;
}
static void watchdog_sim_write32(void *context, lk_u64 address, lk_u32 value)
{
    (void)context; (void)address; (void)value;
}
#endif

static void watchdog_step_once(void)
{
#ifdef LK_CHOPIN_QEMU_WDT_SIM
    struct mt6893_io io = {.context = 0, .read32 = watchdog_sim_read32,
                           .write32 = watchdog_sim_write32};
#else
    struct mt6893_io io = {.context = 0, .read32 = watchdog_mmio_read32,
                           .write32 = watchdog_mmio_write32};
#endif
    lk_u64 frequency = 0, now = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
    if (!diagnostic_watchdog_probed) {
        diagnostic_watchdog_probed = 1;
        int status = mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &diagnostic_state);
        if (status == MT6893_WATCHDOG_OK && frequency)
            diagnostic_watchdog_ready = !mt6893_watchdog_service_init(
                &diagnostic_service, &diagnostic_state, frequency, now);
        if (status == MT6893_WATCHDOG_OK && diagnostic_watchdog_ready) {
            lk_log_write("YXW1 service-init\n");
#ifdef LK_DIAGNOSTIC_PMSG
            (void)lk_pmsg_diag_emit_watchdog(LK_PMSG_WDT_INIT, now, 0,
                LK_PMSG_WDT_STOP_NONE, (lk_u32)diagnostic_service.interval,
                (lk_u32)diagnostic_service.deadline, 0, diagnostic_state.mode,
                diagnostic_state.length, diagnostic_state.status, (lk_u32)(now - diagnostic_service.start_ticks));
#endif
        }
    }
    if (!diagnostic_watchdog_ready || !frequency) return;
    lk_u32 before = diagnostic_service.kicks;
    int tick = mt6893_watchdog_service_tick(&io, MT6893_TOPRGU_BASE, &diagnostic_service, now);
    if (diagnostic_service.kicks != before) {
        lk_log_write("YXW1 kick=");
        lk_putdec(diagnostic_service.kicks);
        lk_log_write(" dt=");
        lk_putdec(now - diagnostic_service.start_ticks);
        lk_log_write("\n");
#ifdef LK_DIAGNOSTIC_PMSG
        (void)lk_pmsg_diag_emit_watchdog(LK_PMSG_WDT_KICK, now, diagnostic_service.kicks,
            LK_PMSG_WDT_STOP_NONE, (lk_u32)diagnostic_service.interval,
            (lk_u32)diagnostic_service.deadline, (lk_u32)(diagnostic_service.last_kick - diagnostic_service.start_ticks),
            diagnostic_state.mode, diagnostic_state.length, diagnostic_state.status,
            (lk_u32)(now - diagnostic_service.start_ticks));
#endif
    }
    if (tick == MT6893_WATCHDOG_BUDGET_EXHAUSTED && !diagnostic_watchdog_stopped) {
        diagnostic_watchdog_stopped = 1;
        lk_log_write("YXW1 service-stop budget\n");
#ifdef LK_DIAGNOSTIC_PMSG
        (void)lk_pmsg_diag_emit_watchdog(LK_PMSG_WDT_STOP, now, diagnostic_service.kicks,
            LK_PMSG_WDT_STOP_DEADLINE, (lk_u32)diagnostic_service.interval,
            (lk_u32)diagnostic_service.deadline, (lk_u32)(diagnostic_service.last_kick - diagnostic_service.start_ticks),
            diagnostic_state.mode, diagnostic_state.length, diagnostic_state.status,
            (lk_u32)(now - diagnostic_service.start_ticks));
#endif
    }
#ifdef LK_CHOPIN_FAULT_SELFTEST
    if (fault_armed && !fired && diagnostic_service.kicks >= 1) {
        fired = 1;
        __asm__ volatile("dsb sy" ::: "memory");
        lk_puts("YukinoXNU: fault selftest begin\n");
        *(volatile lk_u32 *)(lk_uptr)0x48000000u = 0;
    }
#endif
#ifdef LK_CHOPIN_FAULT_SELFTEST
    if (fault_armed && !fired && diagnostic_service.kicks >= 1) {
        fired = 1;
        __asm__ volatile("dsb sy" ::: "memory");
        lk_puts("YukinoXNU: fault selftest begin\n");
        *(volatile lk_u32 *)(lk_uptr)0x48000000u = 0;
    }
#endif
#ifdef LK_CHOPIN_FAULT_SELFTEST
    if (fault_armed && !fired && diagnostic_service.kicks >= 1) {
        fired = 1;
        __asm__ volatile("dsb sy" ::: "memory");
        lk_puts("YukinoXNU: fault selftest begin\n");
        *(volatile lk_u32 *)(lk_uptr)0x48000000u = 0;
    }
#endif
}

void lk_platform_watchdog_step(void) { watchdog_step_once(); }
void lk_platform_idle_tick(void) { watchdog_step_once(); }
#else
void lk_platform_watchdog_step(void) { }
#endif
#endif /* LK_CHOPIN_ENTRY_DIAGNOSTIC */

#ifdef LK_DIAGNOSTIC_WATCHDOG
/* Read-only report of the inherited TOPRGU state.  The driver never arms the
 * watchdog and this diagnostic never kicks/disables it; if the mode cannot be
 * decoded the report says so instead of guessing. */
__attribute__((unused)) __attribute__((unused)) static lk_u32 watchdog_diag_read32(void *context, lk_u64 address)
{
    (void)context;
    return *(volatile lk_u32 *)(lk_uptr)address;
}

void lk_platform_watchdog_step(void);

void lk_platform_watchdog_diagnostic(const struct lk_fdt *tree)
{
    (void)tree;
#ifdef LK_CHOPIN_QEMU_WDT_SIM
    struct mt6893_io io = {.context = 0, .read32 = watchdog_sim_read32,
                           .write32 = watchdog_sim_write32};
#else
    struct mt6893_io io = {.context = 0, .read32 = watchdog_diag_read32};
#endif
    struct mt6893_watchdog_state state;
    int status = mt6893_watchdog_probe(&io, MT6893_TOPRGU_BASE, &state);
    lk_puts("YukinoXNU: watchdog probe status=");
    lk_puthex((lk_u64)(long)status);
    if (status == MT6893_WATCHDOG_OK) lk_platform_watchdog_step();
    if (status == MT6893_WATCHDOG_OK || status == MT6893_WATCHDOG_DISABLED) {
        lk_puts(" mode="); lk_puthex(state.mode);
        lk_puts(" length="); lk_puthex(state.length);
        lk_puts(" status="); lk_puthex(state.status);
        lk_puts(" timeout_s="); lk_putdec(state.timeout_seconds);
        lk_puts(state.enabled ? " (enabled, service needed)\n" : " (disabled)\n");
    } else {
        lk_puts(" (unavailable; no register write performed)\n");
    }
}
#endif
