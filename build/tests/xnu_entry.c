#include <lk/boot.h>
#include <lk/cpu.h>
#include <lk/log.h>
#include <lk/memu.h>
#include <lk/xnu.h>
#include <lk/xnu_abi.h>
#include <lk/adt.h>
#include <lk/endian.h>
#include <lk/fdt.h>
#include <lk/memory.h>

/* QEMU-only eight-CPU proof. The blob is a synthetic contract checker, never
 * advertised as XNU. Production platform gates are overridden only at link. */
extern unsigned char __image_start[] __attribute__((visibility("hidden")));
extern unsigned char __image_end[] __attribute__((visibility("hidden")));
extern unsigned char xnu_fixture_entry[] __attribute__((visibility("hidden")));
extern unsigned char xnu_fixture_callback[] __attribute__((visibility("hidden")));
extern unsigned char xnu_fixture_end[] __attribute__((visibility("hidden")));
volatile struct lk_boot_status lk_boot_status;
static unsigned char payload[1280];
static struct lk_memory_map map;
static struct lk_xnu_boot loaded;
static struct lk_smp_result smp;
static struct lk_memu menu;
static struct lk_fdt fdt;
static lk_u64 original_el, usable_after_prepare;
static int deny_affinity;
static int single_cpu;
static const char *kernel_command;

static void put32(unsigned char *p, lk_u32 v)
{
    for (lk_u32 i = 0; i < 4; ++i) p[i] = (unsigned char)(v >> (i * 8));
}
static void put64(unsigned char *p, lk_u64 v)
{
    for (lk_u32 i = 0; i < 8; ++i) p[i] = (unsigned char)(v >> (i * 8));
}
static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static _Noreturn void failed(const char *reason)
{
    lk_puts("YukinoXNU: XNU flow FAILED: "); lk_puts(reason); lk_puts("\n");
    for (;;) __asm__ volatile("wfe");
}

lk_u64 __real_lk_psci_call(lk_u64, lk_u64, lk_u64, lk_u64, lk_u64);
lk_u64 __wrap_lk_psci_call(lk_u64 conduit, lk_u64 function, lk_u64 a, lk_u64 b, lk_u64 c)
{
    /* Real CPU_OFF runs in assembly. Lie about AFFINITY_INFO to verify that
     * mailbox STOPPING alone cannot expose a ready menu or enter the image. */
    if (deny_affinity && function == 0xc4000004U) return 0;
    return __real_lk_psci_call(conduit, function, a, b, c);
}
void __wrap_lk_platform_xnu_profile(struct lk_xnu_profile *profile)
{
    profile->model = "Synthetic XNU boot contract fixture";
    profile->compatible = "yukino,xnu-fixture";
    profile->unavailable = 0;
    profile->single_cpu = single_cpu;
}

static _Noreturn void entered(struct lk_xnu_boot_args *args, lk_u64 el, lk_u64 control,
                                lk_u64 daif, lk_u64 sp, lk_u64 zero)
{
    if ((lk_uptr)args != loaded.args || el != 4 || (control & 0x1005) ||
        (daif & 0x3c0) != 0x3c0 || sp != loaded.stack_top || zero ||
        map.total_usable != usable_after_prepare || !menu.committed || !lk_smp_quiesced()) failed("entry registers");
    if (lk_xnu_check_args(args) || args->actual_memory_size != 128 * 1024 * 1024 ||
        args->device_tree - args->virtual_base + args->physical_base != loaded.adt ||
        args->device_tree_size != loaded.adt_size || !equal(args->command_line, kernel_command)) failed("boot_args");
    const void *value; lk_u32 size;
    if (lk_adt_lookup((void *)(lk_uptr)loaded.adt, loaded.adt_size,
            "/chosen/memory-map", "RAMDisk", &value, &size) || size != 16 ||
        lk_read_le64(value) != loaded.ramdisk || lk_read_le64((const unsigned char *)value + 8) != 64)
        failed("RAMDisk ADT");
    const unsigned char *ramdisk = (const void *)(lk_uptr)loaded.ramdisk;
    for (lk_u32 i = 0; i < 64; ++i) if (ramdisk[i] != (unsigned char)(i ^ 0x85)) failed("RAMDisk copy");
    if (lk_adt_lookup((void *)(lk_uptr)loaded.adt, loaded.adt_size,
            "/cpus/cpu1", "state", &value, &size) || size != 8 || !equal(value, "running")) failed("boot CPU ADT");
    if (single_cpu && lk_adt_lookup((void *)(lk_uptr)loaded.adt, loaded.adt_size,
            "/cpus/cpu0", "state", &value, &size) != -2) failed("single-CPU ADT");
    for (lk_u32 i = 0; i < 8; ++i) {
        lk_u64 state = lk_psci_call(original_el == 2 ? LK_PSCI_SMC : LK_PSCI_HVC,
                                   0xc4000004U, i, 0, 0);
        if (state != (i == 1 ? 0U : 1U)) failed("actual CPU_OFF state");
    }
    lk_puts("YukinoXNU: XNU ABI entry EL1 x0/ADT/RAMDisk/DAIF/cache passed\n");
    lk_puts("YukinoXNU: XNU CPU_OFF confirmed 7/7 including original entry CPU\n");
    lk_puts("YukinoXNU: XNU flow checks passed\n");
    for (;;) __asm__ volatile("wfe");
}

static void build_payload(void)
{
    const lk_u64 va = 0xfffffff000000000ULL;
    unsigned char *kernel = payload + 96;
    memcpy(payload, "YUKXNU01", 8); put32(payload + 8, 1); put32(payload + 12, 96);
    put64(payload + 16, sizeof(payload)); put64(payload + 24, 96); put64(payload + 32, 1024);
    put64(payload + 40, 1120); put64(payload + 48, 64);
    lk_u32 command_size = 0;
    while (kernel_command[command_size]) ++command_size;
    ++command_size;
    put64(payload + 56, 1184); put64(payload + 64, command_size);
    memcpy(payload + 1184, kernel_command, command_size);
    for (lk_u32 i = 0; i < 64; ++i) payload[1120 + i] = (unsigned char)(i ^ 0x85);
    put32(kernel, 0xfeedfacf); put32(kernel + 4, 0x0100000c); put32(kernel + 12, 2);
    put32(kernel + 16, 2); put32(kernel + 20, 360);
    put32(kernel + 32, 0x19); put32(kernel + 36, 72); memcpy(kernel + 40, "__TEXT", 7);
    put64(kernel + 56, va); put64(kernel + 64, LK_XNU_PAGE_SIZE);
    put64(kernel + 80, 1024); put32(kernel + 88, 5); put32(kernel + 92, 5);
    put32(kernel + 104, 5); put32(kernel + 108, 288);
    put32(kernel + 112, 6); put32(kernel + 116, 68); put64(kernel + 376, va + 800);
    lk_u64 code_size = (lk_uptr)xnu_fixture_end - (lk_uptr)xnu_fixture_entry;
    lk_u64 literal = (lk_uptr)xnu_fixture_callback - (lk_uptr)xnu_fixture_entry;
    if (code_size > 224 || literal + 8 > code_size) failed("fixture code bounds");
    memcpy(kernel + 800, xnu_fixture_entry, code_size);
    put64(kernel + 800 + literal, (lk_uptr)entered);
}

static void selected(void *context)
{
    if (context != &loaded || map.total_usable != usable_after_prepare) failed("late allocation");
    lk_xnu_enter(context);
}
static _Noreturn void continuation(void)
{
    build_payload();
    map.banks[0] = (struct lk_memory_range){0x40000000, 128 * 1024 * 1024}; map.bank_count = 1;
    map.reserved[0] = (struct lk_memory_range){(lk_uptr)__image_start,
        (lk_uptr)__image_end - (lk_uptr)__image_start};
    map.reserved[1] = (struct lk_memory_range){lk_boot_status.args[0], fdt.total_size}; map.reserved_count = 2;
    if (lk_memory_finalize(&map)) failed("memory plan");
    /* Synthetic contract fixture only; this is deliberately not an entropy provider. */
    static const unsigned char fixture_seed[64] = {0x85};
    struct lk_xnu_environment env = {.actual_ram = 128 * 1024 * 1024,
        .counter_frequency = lk_cpu_counter_frequency(), .random_seed = fixture_seed,
        .boot_affinity = lk_xnu_arch_affinity(), .smp = &smp};
    lk_xnu_prepare(&map, (struct lk_memory_range){(lk_uptr)payload, sizeof(payload)}, &env, &loaded);
    if (single_cpu > 1) {
        if (loaded.ready || loaded.status != LK_XNU_UNSUPPORTED || lk_smp_quiesced()) failed("single-CPU command refusal");
        lk_puts("YukinoXNU: single-CPU command rejected before CPU_OFF\n");
        for (;;) __asm__ volatile("wfe");
    }
    if (deny_affinity) {
        if (loaded.ready || !loaded.unavailable || lk_smp_quiesced()) failed("failed OFF gate");
        lk_puts("YukinoXNU: unconfirmed CPU_OFF blocked before menu\n");
    } else {
        if (!loaded.ready || loaded.status || loaded.unavailable) {
            lk_puts(loaded.unavailable); failed("prepare");
        }
        lk_puts("YukinoXNU: XNU flow prepared before menu on CPU1\n");
    }
    usable_after_prepare = map.total_usable;
    static struct lk_memu_entry entry;
    entry.name = "XNU contract fixture"; entry.unavailable = loaded.unavailable;
    entry.boot = selected; entry.context = &loaded;
    if (lk_memu_open(&menu, &entry, 1)) failed("menu");
    lk_memu_run(&menu);
}
static int command(const struct lk_fdt_event *event, void *unused)
{
    (void)unused;
    static const char marker[] = "deny-affinity";
    if (event->type == LK_FDT_PROPERTY && equal(event->name, "bootargs")) {
        const char *text = (const char *)event->value;
        if (event->size == sizeof("single-cpu") && equal(text, "single-cpu")) {
            single_cpu = 1; kernel_command = "-v fixture=1 cpus=1";
        } else if (event->size == sizeof("single-cpu-bad") && equal(text, "single-cpu-bad")) {
            single_cpu = 2; kernel_command = "-v fixture=1 cpus=8";
        } else if (event->size == sizeof("single-cpu-duplicate") && equal(text, "single-cpu-duplicate")) {
            single_cpu = 3; kernel_command = "-v fixture=1 cpus=1 cpus=1";
        }
    }
    if (event->type == LK_FDT_PROPERTY && equal(event->name, "bootargs") && event->size == sizeof(marker)) {
        deny_affinity = 1;
        for (lk_u32 i = 0; i < sizeof(marker); ++i) if (event->value[i] != (unsigned char)marker[i]) deny_affinity = 0;
    }
    return 0;
}
_Noreturn void lk_main(lk_u64 x0, lk_u64 x1, lk_u64 x2, lk_u64 x3, lk_u64 el, lk_u64 sctlr)
{
    (void)x1; (void)x2; (void)x3;
    lk_log_init(); original_el = el; lk_boot_status.args[0] = x0;
    kernel_command = "-v fixture=1";
    if (sctlr & 5 || lk_fdt_open((const void *)(lk_uptr)x0, LK_FDT_MAX_SIZE, &fdt) ||
        lk_fdt_visit(&fdt, command, 0)) failed("entry FDT");
    lk_cpu_enable_icache(el);
    lk_puts("YukinoXNU: XNU flow fixture EL"); lk_putdec(el); lk_puts("\n");
    struct lk_smp_config config = {.count = 8, .conduit = el == 2 ? LK_PSCI_SMC : LK_PSCI_HVC};
    for (lk_u32 i = 0; i < 8; ++i) config.affinity[i] = i;
    if (lk_smp_start(&config, &smp)) failed("SMP start");
    smp.main = 1;
    if (lk_smp_handoff(&smp, continuation)) failed("CPU1 main handoff");
    failed("handoff returned");
}
