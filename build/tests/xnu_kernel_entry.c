#include <lk/boot.h>
#include <lk/cpu.h>
#include <lk/entropy.h>
#include <lk/fdt.h>
#include <lk/log.h>
#include <lk/memory.h>
#include <lk/memu.h>
#include <lk/xnu.h>
#include <lk/xnu_payload.h>
#include <lk/endian.h>
#if defined(LK_DIAGNOSTIC_RNG) || defined(LK_XNU_SMP_TEST)
#include <lk/secure_rng.h>
#include <lk/adt.h>
#include <lk/xnu_trace.h>
static void __attribute__((unused)) trace_callback(lk_u64 stage, lk_u64 esr, lk_u64 elr, lk_u64 far)
{
    if (stage >= 0x100) {
        char text[] = {(char)stage, 0}; lk_puts(text); return;
    }
    lk_puts("YukinoXNU: trace-stage="); lk_puthex(stage);
    if (stage == 0xff) {
        lk_u64 level;__asm__ volatile("mrs %0,CurrentEL":"=r"(level));
        lk_puts(" EL=");lk_putdec(level>>2);
        lk_puts(" ESR="); lk_puthex(esr); lk_puts(" ELR="); lk_puthex(elr);
        lk_puts(" FAR="); lk_puthex(far);
    }
    lk_puts("\n");
}
static int __attribute__((unused)) trace_io(const struct lk_fdt *tree, struct lk_memory_range *io)
{
    (void)tree; *io = (struct lk_memory_range){0x08000000, 0x02000000}; return 0;
}
/* Deterministic EL3 firmware is only a protocol fixture, never phone entropy. */
static int firmware_tree(struct lk_adt_writer *w, const struct lk_xnu_environment *env)
{
    (void)env;
    lk_u32 fid = 0x8200026a, argument = 0x74726e67;
#ifdef LK_XNU_GUI_TEST
    const struct lk_framebuffer *fb=env->framebuffer;
    if(!fb || lk_adt_begin(w,"yukino-framebuffer") ||
       lk_adt_string(w,"compatible","yukino,ram-framebuffer") ||
       lk_adt_u64_pair(w,"reg",fb->base,fb->size) ||
       lk_adt_property(w,"width",&fb->width,4) || lk_adt_property(w,"height",&fb->height,4) ||
       lk_adt_property(w,"stride",&fb->stride,4) || lk_adt_property(w,"format",&fb->format,4) || lk_adt_end(w))return -1;
#endif
#ifdef LK_XNU_WIFI_OWNER_TEST
    /* Exercise the native IOService/power lifecycle with no radio or DMA.
     * Missing firmware must make it exit before touching corot registers. */
    if(lk_adt_begin(w,"wlan") ||
       lk_adt_string(w,"compatible","qemu,wifi-owner-no-hardware") || lk_adt_end(w))return -1;
#endif
#ifdef LK_XNU_SMP_TEST
    (void)fid;(void)argument;
    return
#else
    return lk_adt_begin(w, "yukino-entropy") ||
        lk_adt_string(w, "compatible", "mediatek,mt6985-sec-rng") ||
        lk_adt_property(w, "method-fid", &fid, 4) ||
        lk_adt_property(w, "argument", &argument, 4) || lk_adt_end(w) ||
#endif
        lk_adt_begin(w,"yukino-storage") ||
        lk_adt_string(w,"compatible","qemu,virtio-blk-mmio") ||
        lk_adt_u64_pair(w,"reg",0x0a000000,0x4000) || lk_adt_end(w);
}
#endif

/* Real-kernel QEMU probe only. This wrapper is never linked into a phone image.
 * Single CPU, 512 MiB: the model is specified by xnu-kernel-smoke.py, not FDT. */
extern unsigned char __image_start[] __attribute__((visibility("hidden")));
extern unsigned char __image_end[] __attribute__((visibility("hidden")));
extern unsigned char __core_end[] __attribute__((visibility("hidden")));
volatile struct lk_boot_status lk_boot_status;
static struct lk_memory_map map;
static struct lk_xnu_boot kernel;
static struct lk_smp_result smp;
static struct lk_memu menu;
/* Test-only QEMU model selection; not a production hardware inventory path.
 * The runner explicitly requests either 512M or 16G and checks this marker. */
static int high_ram_fixture;
static lk_u64 fixture_ram_size;
static int map_collision_fixture;
static int fixture_psci_method;
static int entry_fault_fixture;
static void __attribute__((noinline,noreturn)) entry_fault_instruction(void)
{__asm__ volatile(".inst 0");for(;;)__asm__ volatile("wfe");}
static int model(const struct lk_fdt_event *e, void *unused)
{
    (void)unused;
    static int memory;
    if (e->depth != 1) return 0;
    if (e->type == LK_FDT_NODE_BEGIN) {
        const char *a=e->name, *b="memory@40000000";
        while (*a && *a == *b) {++a; ++b;}
        memory = *a == *b;
    } else if (memory && e->type == LK_FDT_PROPERTY && e->size == 16 &&
               e->name[0]=='r' && e->name[1]=='e' && e->name[2]=='g' && !e->name[3]) {
        fixture_ram_size=(lk_u64)lk_read_be32(e->value+8)<<32|lk_read_be32(e->value+12);
        high_ram_fixture = lk_read_be32(e->value)==0 && lk_read_be32(e->value+4)==0x40000000 &&
                           (fixture_ram_size==12ULL*1024*1024*1024 || fixture_ram_size==16ULL*1024*1024*1024);
        map_collision_fixture = lk_read_be32(e->value)==0 && lk_read_be32(e->value+4)==0x40000000 &&
                                lk_read_be32(e->value+8)==0 && lk_read_be32(e->value+12)==0x40000000;
    }
    return 0;
}

static int resources(const struct lk_fdt *tree, struct lk_xnu_io *io)
{
    struct lk_memory_range gic[2], uart; lk_u32 count;
    if (lk_fdt_root_resources(tree, "arm,gic-v3", 0x08000000, gic, 2, &count) || count != 2 ||
        lk_fdt_root_resources(tree, "arm,pl011", 0x09000000, &uart, 1, &count) || count != 1) return -1;
    *io = (struct lk_xnu_io){.soc = {0x08000000, 0x02000000},
        .gicd = gic[0], .gicr = gic[1], .pl011 = uart};
    return 0;
}
void __wrap_lk_platform_xnu_profile(struct lk_xnu_profile *profile)
{
    *profile = (struct lk_xnu_profile){.model = "YukinoXNU real-kernel QEMU probe",
        .compatible = "qemu,virt", .resources = resources};
#ifdef LK_DIAGNOSTIC_RNG
    profile->describe = firmware_tree;
    profile->single_cpu = 1;
    profile->trace_io = trace_io;
#endif
#ifdef LK_XNU_SMP_TEST
    profile->single_cpu=0;profile->psci_method=fixture_psci_method;profile->sparse_memory=1;
    profile->describe=firmware_tree;profile->trace_io=trace_io;
#endif
}
static _Noreturn void blocked(const char *reason)
{
    lk_puts("YukinoXNU: real-kernel probe blocked: "); lk_puts(reason); lk_puts("\n");
    for (;;) __asm__ volatile("wfe");
}
static void enter_test_kernel(void *context)
{
    if(entry_fault_fixture)((struct lk_xnu_boot *)context)->entry=(lk_uptr)entry_fault_instruction;
#ifdef LK_XNU_SMP_TEST
    lk_u64 level;
    __asm__ volatile("mrs %0,CurrentEL":"=r"(level));
    if(level==8){
        /* Poison test-only inherited EL2 state. Actual native EL1 identity,
         * timer IRQs and SMP must still work after the production handoff. */
        lk_puts("YukinoXNU: cold EL2 fixture: poisoned virtual identity/timer/GIC\n");
        lk_u64 wrong=0x55, offset=0x123000;
        __asm__ volatile("msr vmpidr_el2,%0\n\tmsr vpidr_el2,xzr\n\t"
            "msr cntvoff_el2,%1\n\tmsr cnthctl_el2,xzr\n\t"
            "msr S3_4_C12_C9_5,xzr\n\tisb"::"r"(wrong),"r"(offset):"memory");
        lk_u64 mmfr0,mmfr1;
        __asm__ volatile("mrs %0,id_aa64mmfr0_el1\n\tmrs %1,id_aa64mmfr1_el1"
                         :"=r"(mmfr0),"=r"(mmfr1));
        if((mmfr0>>56)&15){
            lk_u64 reads=1ULL<<26,writes=(1ULL<<29)|(1ULL<<38),debug=1ULL<<9,insn=1ULL<<51;
            __asm__ volatile("msr S3_4_C1_C1_4,%0\n\tmsr S3_4_C1_C1_5,%1\n\t"
                "msr S3_4_C3_C1_5,%2\n\tmsr S3_4_C1_C1_6,%3\n\tisb"
                ::"r"(reads),"r"(writes),"r"(debug),"r"(insn):"memory");
            lk_u64 check;
            __asm__ volatile("mrs %0,S3_4_C1_C1_5":"=r"(check));
            if(check!=writes)blocked("FGT trap fixture readback");
            lk_puts("YukinoXNU: EL2 FGT traps poisoned (VBAR/SCTLR/MPIDR/OSLAR/ERET)\n");
        }
        if((mmfr1>>40)&15){
            lk_u64 trap=1ULL<<6;
            __asm__ volatile("msr S3_4_C1_C2_2,%0\n\tisb"::"r"(trap):"memory");
            lk_puts("YukinoXNU: EL2 HCX interrupt trap poisoned\n");
        }
    }
#endif
    lk_xnu_enter(context);
}
_Noreturn void lk_main(lk_u64 x0, lk_u64 x1, lk_u64 x2, lk_u64 x3, lk_u64 el, lk_u64 sctlr)
{
    (void)x1; (void)x2; (void)x3;
    lk_log_init();
    lk_puts("YukinoXNU: real-kernel probe EL"); lk_putdec(el); lk_puts("\n");
    fixture_psci_method=el==2 ? LK_PSCI_SMC:LK_PSCI_HVC;
    if (sctlr & 5) blocked("entry MMU/cache state");
    lk_cpu_enable_icache(el);
    struct lk_fdt fdt; lk_u64 begin = 0, end = 0;
    if (lk_fdt_open((void *)(lk_uptr)x0, LK_FDT_MAX_SIZE, &fdt)) blocked("FDT");
    const unsigned char *option;lk_u32 option_size;
    static const char fault_option[]="xnu-entry-fault";
    if(!lk_fdt_chosen_property(&fdt,"bootargs",&option,&option_size) &&
       option_size==sizeof(fault_option)){
        entry_fault_fixture=1;
        for(unsigned i=0;i<sizeof(fault_option);++i)
            if(option[i]!=(unsigned char)fault_option[i])entry_fault_fixture=0;
    }
    if (lk_fdt_visit(&fdt, model, 0)) blocked("test model");
    int a = lk_fdt_chosen_u64(&fdt, "linux,initrd-start", &begin);
    int b = lk_fdt_chosen_u64(&fdt, "linux,initrd-end", &end);
    if ((a != -2 || b != -2) && (a || b || end <= begin)) blocked("initrd bounds");
    struct lk_memory_range source = lk_xnu_embedded_payload();
    lk_puts(source.size ? "YukinoXNU: probe XNU source=embedded\n" : "YukinoXNU: probe XNU source=initrd\n");
    if (!source.size) source = (struct lk_memory_range){begin, end - begin};
    if (!source.size) blocked("kernel payload missing");
    map.banks[0] = (struct lk_memory_range){0x40000000, 512ULL * 1024 * 1024}; map.bank_count = 1;
    map.reserved[0] = (struct lk_memory_range){(lk_uptr)__image_start,
        (lk_uptr)__image_end - (lk_uptr)__image_start};
    map.reserved[1] = (struct lk_memory_range){x0, fdt.total_size};
    map.reserved_count = 2;
    lk_u64 actual_ram = (map_collision_fixture ? 1024ULL : 512ULL) * 1024 * 1024;
    if (high_ram_fixture) {
        actual_ram = fixture_ram_size;
#ifdef LK_XNU_SMP_TEST
        /* A stale 16G FDT ceiling must be clamped to the selected 12G/16G
         * hardware-inventory fixture before publishing any usable range. */
        map.banks[0].size=16ULL*1024*1024*1024;
        map.reserved[map.reserved_count++]=(struct lk_memory_range){0x48000000,32*1024*1024};
        map.reserved[map.reserved_count++]=(struct lk_memory_range){0x80000000,32*1024*1024};
        map.reserved[map.reserved_count++]=(struct lk_memory_range){0x240000000,32*1024*1024};
        lk_puts("YukinoXNU: QEMU full-RAM fixture, three excluded memory holes\n");
#else
        /* Match the first usable captured corot range, including its end gap. */
        map.banks[1] = (struct lk_memory_range){0x140000000, 0xffffe000}; map.bank_count = 2;
        map.reserved[map.reserved_count++] = map.banks[0];
        lk_puts("YukinoXNU: QEMU high-RAM fixture, XNU window above 4 GiB\n");
#endif
    }
#if defined(LK_DIAGNOSTIC_RNG) || defined(LK_XNU_SMP_TEST)
    map.reserved[map.reserved_count++] = (struct lk_memory_range){0x5e000000, 4096};
#endif
    if (end > begin) map.reserved[map.reserved_count++] = (struct lk_memory_range){begin, end - begin};
#if defined(LK_XNU_GUI_TEST)
    const struct lk_framebuffer video={.base=0x5d002000,.size=1220ULL*2712*4,
        .width=1220,.height=2712,.stride=1220*4,.format=LK_PIXEL_XRGB8888};
    map.reserved[map.reserved_count++] = (struct lk_memory_range){video.base,video.size};
#elif defined(LK_XNU_NATIVE_VIDEO_TEST)
    const struct lk_framebuffer video = {.base = 0x5d002000, .size = 960 * 720 * 4,
        .width = 960, .height = 720, .stride = 960 * 4, .format = LK_PIXEL_XRGB8888};
    map.reserved[map.reserved_count++] = (struct lk_memory_range){video.base, video.size};
#endif
    if (lk_memory_finalize(&map)) blocked("memory ownership");
    struct lk_smp_config config = {.count = 1, .conduit = el == 2 ? LK_PSCI_SMC : LK_PSCI_HVC};
#ifdef LK_DIAGNOSTIC_RNG
    config.conduit = LK_PSCI_SMC;
    struct lk_secure_rng_config rng = {0x8200026a, 0x74726e67};
    if (lk_secure_rng_configure(&rng)) blocked("firmware fixture configuration");
#endif
#ifdef LK_XNU_SMP_TEST
    config.count=8;
    for(unsigned i=0;i<8;++i)config.affinity[i]=i;
#endif
    if (lk_smp_start(&config, &smp)) blocked("PSCI initialization");
    unsigned char seed[LK_ENTROPY_SEED_SIZE];
    if (lk_entropy_seed(seed)) blocked("hardware entropy unavailable");
#if defined(LK_DIAGNOSTIC_RNG) || defined(LK_XNU_SMP_TEST)
    const struct lk_xnu_trace_config trace = {.callback = (lk_uptr)trace_callback,
        .code = {(lk_uptr)__image_start, (lk_uptr)__core_end - (lk_uptr)__image_start},
        .framebuffer = {0x5e000000, 4096}};
#endif
    const struct lk_xnu_environment env = {.actual_ram = actual_ram,
        .random_seed = seed, .counter_frequency = lk_cpu_counter_frequency(),
#if defined(LK_XNU_NATIVE_VIDEO_TEST) || defined(LK_XNU_GUI_TEST)
        .framebuffer = &video,
#endif
#ifdef LK_XNU_GUI_TEST
        .display_dpi=446,
#endif
        .tree = &fdt, .boot_affinity = lk_xnu_arch_affinity(), .smp = &smp,
#if defined(LK_DIAGNOSTIC_RNG) || defined(LK_XNU_SMP_TEST)
        .trace = &trace,
#endif
    };
    lk_xnu_prepare(&map, source, &env, &kernel);
    lk_entropy_clear(seed);
    if (!kernel.ready) blocked(kernel.unavailable);
#ifdef LK_DIAGNOSTIC_RNG
    if (map_collision_fixture) {
        /* Deliberately corrupt this test-only sidecar AFTER producer validation.
         * The kernel must refuse the collision without replacing its RAM TTE. */
        volatile lk_u64 *trace_data = (void *)(lk_uptr)(kernel.args + LK_XNU_TRACE_OFFSET);
        trace_data[(LK_XNU_TRACE_HEADER + 2*16)/8] = kernel.physical_base;
        lk_puts("YukinoXNU: QEMU trace map-collision fixture\n");
    }
#endif
    lk_puts("YukinoXNU: real XNU prepared before menu\n");
    static struct lk_memu_entry item;
    item = (struct lk_memu_entry){.name = "Real XNU (QEMU probe only)",
        .boot = enter_test_kernel, .context = &kernel};
    if (lk_memu_open(&menu, &item, 1)) blocked("menu");
    lk_memu_run(&menu);
}
