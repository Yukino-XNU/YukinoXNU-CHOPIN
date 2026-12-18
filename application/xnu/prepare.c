#include <lk/xnu.h>
#include <lk/xnu_abi.h>
#include <lk/xnu_payload.h>
#include <lk/adt.h>
#include <lk/memory.h>
#include <lk/xnu_trace.h>
#include <lk/ios_identity.h>

_Static_assert(sizeof(struct lk_xnu_boot_args) <= LK_XNU_ADT_OFFSET, "boot_args before ADT");
_Static_assert(LK_XNU_TRACE_OFFSET >= sizeof(struct lk_xnu_boot_args) &&
               LK_XNU_TRACE_OFFSET + LK_XNU_TRACE_SIZE <= LK_XNU_ADT_OFFSET, "private trace sidecar before ADT");
_Static_assert(LK_XNU_ADT_OFFSET + LK_ADT_MAX_SIZE <= LK_XNU_STACK_OFFSET, "ADT before handoff stack");
_Static_assert(LK_XNU_STACK_OFFSET + LK_XNU_PAGE_SIZE == LK_XNU_METADATA_SIZE, "reserved handoff stack");

static void blocked(struct lk_xnu_boot *boot, int status, const char *reason)
{
    boot->status = status; boot->unavailable = reason; boot->ready = 0;
}
static void put64(unsigned char *p, lk_u64 v)
{
    for (lk_u32 i = 0; i < 8; ++i) p[i] = (unsigned char)(v >> (i * 8));
}

static int platform_compatible(struct lk_adt_writer *w, const char *primary)
{
    char names[128]; lk_u32 n = 0;
    const char generic[] = "yukino,arm64";
    if (!primary) return -1;
    while (primary[n] && n < sizeof(names) - sizeof(generic) - 1) {
        names[n] = primary[n]; ++n;
    }
    if (primary[n]) return -1;
    names[n++] = 0;
    memcpy(names + n, generic, sizeof(generic));
    return lk_adt_property(w, "compatible", names, n + sizeof(generic));
}

static int argument(const char *command,const char *wanted)
{
    lk_u64 length=0;while(wanted[length])++length;
    while(*command){
        while(*command==' ')++command;
        const char *word=command;while(*command && *command!=' ')++command;
        if((lk_u64)(command-word)==length){
            unsigned i=0;while(i<length && word[i]==wanted[i])++i;
            if(i==length)return 1;
        }
    }
    return 0;
}
static int ios_mode(const char *command){return argument(command,"yukino-ios-userland=1");}
static int tree(struct lk_xnu_boot *boot, const struct lk_xnu_image *image,
                  const struct lk_xnu_profile *profile, const struct lk_xnu_environment *env,
                  lk_u64 dram_base, const char *command, const struct lk_memory_map *map)
{
    struct lk_adt_writer w;
    int development=ios_mode(command) && argument(command,"yukino-desktop=1");
    lk_u32 method=profile->psci_method ? (lk_u32)profile->psci_method:LK_PSCI_SMC;
    if (lk_adt_init(&w, (void *)(lk_uptr)boot->adt, LK_ADT_MAX_SIZE) ||
        lk_adt_begin(&w, "device-tree") || lk_adt_string(&w, "model", ios_mode(command) ? lk_ios_product:profile->model) ||
        platform_compatible(&w, ios_mode(command) ? lk_ios_board:profile->compatible) ||
        (ios_mode(command) && lk_adt_string(&w,"target-type",lk_ios_target)) ||
        (development && lk_adt_string(&w,"serial-number",lk_ios_development_serial)) ||
        lk_adt_begin(&w, "chosen") || lk_adt_string(&w, "boot-args", command) ||
        lk_adt_string(&w, "firmware-version", "YukinoXNU") ||
        lk_adt_property(&w, "dram-base", &dram_base, sizeof(dram_base)) ||
        lk_adt_property(&w, "dram-size", &env->actual_ram, sizeof(env->actual_ram)) ||
        lk_adt_property(&w, "psci-method", &method, sizeof(method)) ||
        (env->random_seed && lk_adt_property(&w, "random-seed", env->random_seed, 64))) return -1;
    if(ios_mode(command)){
        lk_u32 scale=3;
        if(lk_adt_property(&w,"boot-manifest-hash",lk_ios_boot_manifest,sizeof(lk_ios_boot_manifest)) ||
           lk_adt_string(&w,"crypto-hash-method","sha2-384") ||
           lk_adt_string(&w,"system-firmware-version","YukinoXNU") ||
           lk_adt_string(&w,"yukino-hardware-platform",profile->compatible) ||
           lk_adt_property(&w,"chip-id",&lk_ios_chip_id,4) ||
           lk_adt_property(&w,"unique-chip-id",&lk_ios_development_id,8) ||
           lk_adt_property(&w,"display-scale",&scale,sizeof(scale)))return -1;
    }
    /* Explicit local development desktop profile, matching ios-sweet's
     * native development-device path. No authenticated production identity. */
    if(development){
        lk_u32 development=0,security=1;
        /* MobileGestalt uses these identity inputs when hashing a local app
         * installation ID. Without them it waits for absent Apple radios.
         * No network service, hardware capability or real MAC is published. */
        if(lk_adt_property(&w,"mac-address-wifi0",lk_ios_development_wifi,6) ||
           lk_adt_property(&w,"mac-address-bluetooth0",lk_ios_development_bluetooth,6))return -1;
        if(lk_adt_property(&w,"certificate-production-status",&development,4) ||
           lk_adt_property(&w,"effective-production-status-ap",&development,4) ||
           lk_adt_property(&w,"certificate-security-mode",&security,4) ||
           lk_adt_property(&w,"effective-security-mode-sep",&security,4))return -1;
    }
    if(lk_adt_begin(&w,"memory-map"))return -1;
    for (lk_u32 i = 0; i < image->count; ++i) {
        char key[24] = "Kernel-";
        lk_u32 j = 0;
        while (j < 16 && image->segments[i].name[j]) { key[7 + j] = image->segments[i].name[j]; ++j; }
        key[7 + j] = 0;
        if (!j || lk_adt_u64_pair(&w, key, boot->physical_base +
                (image->segments[i].address - image->virtual_base), image->segments[i].size)) return -1;
    }
    if (lk_adt_u64_pair(&w, "BootArgs", boot->args, sizeof(struct lk_xnu_boot_args)) ||
        lk_adt_u64_pair(&w, "DeviceTree", boot->adt, 0) ||
        (boot->ramdisk_size && lk_adt_u64_pair(&w, "RAMDisk", boot->ramdisk, boot->ramdisk_size)) ||
        lk_adt_end(&w) || lk_adt_end(&w) || lk_adt_begin(&w, "memory") ||
        lk_adt_string(&w, "device_type", "memory") ||
        lk_adt_u64_pair(&w, "reg", boot->physical_base, boot->memory_size) || lk_adt_end(&w)) return -1;
    /* XNU's generic ARM64 defaults are counts of Apple's 24 MHz clock.
     * This existing ADT interface takes picoseconds; XNU converts them to the
     * actual timebase. Keep 250/125 ms lock deadlines and a 10 us spin window.
     * Do not disable deadlock detection or extend deadlines for emulation. */
    const lk_u64 lock_ps=250000000000ULL,ticket_ps=125000000000ULL;
    const lk_u64 spin_ps=10000000ULL,panic_ps=524288000000ULL;
    if(lk_adt_begin(&w,"machine-timeouts") ||
       lk_adt_property(&w,"lock",&lock_ps,8) ||
       lk_adt_property(&w,"ticket-lock",&ticket_ps,8) ||
       lk_adt_property(&w,"mutex-spin",&spin_ps,8) ||
       lk_adt_property(&w,"lock-panic",&panic_ps,8) || lk_adt_end(&w))return -1;
    /* CPU suspend/resume and peripheral wake restoration are not implemented
     * by the native platform. Advertise that limitation to root-domain policy
     * before it attempts to quiesce CPUs after display idle. Display blanking
     * and ordinary per-CPU idle remain independent of system suspend. */
    lk_u32 sleep_disabled=1;
    if(lk_adt_begin(&w,"defaults") ||
       lk_adt_property(&w,"sleep-disabled",&sleep_disabled,4))return -1;
    if(ios_mode(command)){
        lk_u32 no_effaceable=1;
        if(lk_adt_property(&w,"no-effaceable-storage",&no_effaceable,4))return -1;
    }
    if(lk_adt_end(&w))return -1;
    if(ios_mode(command)){
        lk_u32 home=2,opposed=1;
        if(lk_adt_begin(&w,"buttons") || lk_adt_property(&w,"home-button-type",&home,4) ||
           lk_adt_property(&w,"opposed-power-vol-buttons",&opposed,4) || lk_adt_end(&w))return -1;
        if(lk_adt_begin(&w,"product"))return -1;
        for(unsigned i=0;i<sizeof(lk_ios_product_ui)/sizeof(lk_ios_product_ui[0]);++i)
            if(lk_adt_property(&w,lk_ios_product_ui[i].name,lk_ios_product_ui[i].data,
                               lk_ios_product_ui[i].size))return -1;
        if(lk_adt_end(&w))return -1;
    }
    if(profile->sparse_memory){
        static unsigned char extents[LK_MEMORY_MAX_USABLE*16];
        lk_u32 count=0;
        lk_u64 limit=boot->physical_base+boot->memory_size;
        for(lk_u32 i=0;i<map->usable_count;++i){
            lk_u64 begin=map->usable[i].base,end=begin+map->usable[i].size;
            if(begin<boot->physical_base)begin=boot->physical_base;
            if(end>limit)end=limit;
            begin=(begin+LK_XNU_PAGE_SIZE-1)&~(LK_XNU_PAGE_SIZE-1);
            end&=~(LK_XNU_PAGE_SIZE-1);
            if(begin>=end)continue;
            put64(extents+count*16,begin);put64(extents+count*16+8,end-begin);++count;
        }
        if(!count || lk_adt_begin(&w,"yukino-memory") ||
           lk_adt_property(&w,"usable-ranges",extents,count*16) || lk_adt_end(&w))return -1;
    }
    if (profile->single_cpu && (!env->smp || !env->smp->requested)) {
        lk_u64 mpidr, midr;
        __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
        __asm__ volatile("mrs %0, midr_el1" : "=r"(midr));
        mpidr &= LK_MPIDR_AFFINITY_MASK;
        unsigned char affinity[8], midr_bytes[8];
        lk_u32 core = 0, die = 0;
        put64(affinity, mpidr); put64(midr_bytes, midr);
        if (lk_adt_begin(&w, "cpus") || lk_adt_begin(&w, "cpu0") ||
            lk_adt_string(&w, "device_type", "cpu") ||
            lk_adt_string(&w, "compatible", "arm,armv8") ||
            lk_adt_property(&w, "reg", affinity, 8) ||
            lk_adt_property(&w, "midr", midr_bytes, 8) ||
            lk_adt_property(&w, "cluster-core-id", &core, 4) ||
            lk_adt_property(&w, "die-cluster-id", &die, 4) ||
            lk_adt_property(&w, "timebase-frequency", &env->counter_frequency, 4) ||
            lk_adt_string(&w, "state", "running") ||
            lk_adt_end(&w) || lk_adt_end(&w)) return -1;
    } else if (env->smp && env->smp->requested && env->smp->requested <= LK_SMP_MAX_CPUS) {
        if (lk_adt_begin(&w, "cpus")) return -1;
        for (lk_u32 i = 0; i < env->smp->requested; ++i) {
            if (!(env->smp->passed_mask & (1U << i))) continue;
            if (profile->single_cpu && lk_smp_cpus[i].target != env->boot_affinity) continue;
            char name[6] = "cpu"; lk_u32 at = 3;
            if (i >= 10) name[at++] = '1';
            name[at++] = '0' + i % 10; name[at] = 0;
            unsigned char affinity[8], midr[8];
            lk_u32 core=i,die=0;
            put64(affinity, lk_smp_cpus[i].target); put64(midr, lk_smp_cpus[i].midr);
            if (lk_adt_begin(&w, name) || lk_adt_string(&w, "device_type", "cpu") ||
                lk_adt_string(&w, "compatible", "arm,armv8") ||
                lk_adt_property(&w, "reg", affinity, 8) || lk_adt_property(&w, "midr", midr, 8) ||
                lk_adt_property(&w,"cluster-core-id",&core,4) || lk_adt_property(&w,"die-cluster-id",&die,4) ||
                lk_adt_property(&w, "timebase-frequency", &env->counter_frequency, 4) ||
                lk_adt_string(&w, "state", lk_smp_cpus[i].target == env->boot_affinity ? "running" : "halted") ||
                lk_adt_end(&w)) return -1;
        }
        if (lk_adt_end(&w)) return -1;
    }
    if (profile->resources) {
        struct lk_xnu_io io = {0};
        if (profile->resources(env->tree, &io))return -1;
        if(ios_mode(command)){io.framebuffer=env->framebuffer;io.display_dpi=env->display_dpi;}
        if(lk_xnu_write_io(&w,&io))return -1;
    }
    if (profile->describe && profile->describe(&w, env)) return -1;
    if (lk_adt_end(&w) || lk_adt_finish(&w, &boot->adt_size)) return -1;
    const void *value; lk_u32 size;
    if (lk_adt_lookup((const void *)(lk_uptr)boot->adt, boot->adt_size,
                     "/chosen/memory-map", "DeviceTree", &value, &size) || size != 16) return -1;
    put64((unsigned char *)(lk_uptr)value + 8, boot->adt_size);
    return 0;
}

void lk_xnu_prepare(struct lk_memory_map *map, struct lk_memory_range source,
                     const struct lk_xnu_environment *env, struct lk_xnu_boot *boot)
{
    if (!boot) return;
    memset(boot, 0, sizeof(*boot));
    blocked(boot, LK_XNU_NO_KERNEL, "XNU kernel payload missing");
    if (!source.size) return;
    if (!map || !source.base || source.size > ~(lk_u64)0 - source.base ||
        map->bank_count > LK_MEMORY_MAX_BANKS || map->reserved_count > LK_MEMORY_MAX_RESERVED) {
        blocked(boot, LK_XNU_INVALID, "XNU payload RAM bounds invalid"); return;
    }
    int ram = 0, reserved = 0;
    for (lk_u32 i = 0; i < map->bank_count; ++i)
        if (lk_memory_range_contains(&map->banks[i], &source)) ram = 1;
    for (lk_u32 i = 0; i < map->reserved_count; ++i)
        if (lk_memory_range_contains(&map->reserved[i], &source)) reserved = 1;
    if (!ram || !reserved) { blocked(boot, LK_XNU_INVALID, "XNU payload is not reserved RAM"); return; }
    struct lk_xnu_payload payload;
    int status = lk_xnu_payload_open((const void *)(lk_uptr)source.base, source.size, &payload);
    if (status) {
        blocked(boot, status, status == LK_XNU_UNSUPPORTED ? "XNU payload container unsupported; expected YUKXNU01 or Mach-O" :
                                                         "XNU payload container validation failed"); return;
    }
    struct lk_xnu_image image;
    status = lk_xnu_inspect(payload.kernel, payload.kernel_size, &image);
    if (status) {
        blocked(boot, status, status == LK_XNU_UNSUPPORTED ? "XNU Mach-O requirements or relocations unsupported" :
                                                         "XNU Mach-O validation failed"); return;
    }
    struct lk_xnu_profile profile = {0};
    lk_platform_xnu_profile(&profile);
    if (profile.single_cpu) {
        /* Require an explicit payload; never silently override CPU options. */
        const char *p = payload.command_line;
        int one = 0;
        while (*p) {
            while (*p == ' ') ++p;
            const char *word = p;
            while (*p && *p != ' ') ++p;
            if (p - word >= 5 && word[0] == 'c' && word[1] == 'p' && word[2] == 'u' &&
                word[3] == 's' && word[4] == '=') {
                if (p - word != 6 || word[5] != '1' || one++) {
                    blocked(boot, LK_XNU_UNSUPPORTED, "XNU bring-up requires exactly cpus=1"); return;
                }
            }
        }
        if (!one) { blocked(boot, LK_XNU_UNSUPPORTED, "XNU bring-up requires cpus=1"); return; }
    }
    lk_u64 tail = LK_XNU_METADATA_SIZE + ((payload.ramdisk_size + LK_XNU_PAGE_SIZE - 1) & ~(LK_XNU_PAGE_SIZE - 1));
    if(!env || !env->actual_ram){blocked(boot,LK_XNU_HANDOFF_MISSING,"Hardware RAM size unavailable");return;}
    if(!env->random_seed){blocked(boot,LK_XNU_HANDOFF_MISSING,"XNU hardware random seed unavailable");return;}
    lk_u64 dram_base=map->banks[0].base;
    for(lk_u32 i=1;i<map->bank_count;++i)if(map->banks[i].base<dram_base)dram_base=map->banks[i].base;
    if(env->actual_ram>~(lk_u64)0-dram_base){blocked(boot,LK_XNU_INVALID,"Hardware RAM size overflow");return;}
    lk_u64 hardware_end=dram_base+env->actual_ram;
    lk_u64 base, window = 0;
    lk_u64 minimum_window = (image.size + tail + 16 * 1024 * 1024 + LK_XNU_BASE_ALIGN - 1) & ~(LK_XNU_BASE_ALIGN - 1);
    if (lk_memory_find(map, minimum_window, LK_XNU_BASE_ALIGN, LK_XNU_BASE_ALIGN, hardware_end, &base)) {
        blocked(boot, LK_XNU_NO_MEMORY, "No safe RAM range for XNU and boot data"); return;
    }
    /* Default profiles use one contiguous range. Sparse profiles describe
     * the larger aperture plus explicit usable extents; native pmap retires
     * its reserved holes. memSizeActual is always the hardware inventory. */
    for (lk_u32 i = 0; i < map->usable_count; ++i)
        if (lk_memory_range_contains(&map->usable[i], &(struct lk_memory_range){base, image.size + tail}))
            window = map->usable[i].base + map->usable[i].size - base;
    if(profile.sparse_memory){
        for(lk_u32 i=0;i<map->usable_count;++i){
            lk_u64 end=map->usable[i].base+map->usable[i].size;
            if(end>hardware_end)end=hardware_end;
            if(end>base && end-base>window)window=end-base;
        }
    }
    if(window>hardware_end-base)window=hardware_end-base;
    if (window > ~(lk_u64)0 - image.virtual_base) window = ~(lk_u64)0 - image.virtual_base;
    window &= ~(LK_XNU_BASE_ALIGN - 1);
    if (window < image.size + tail) { blocked(boot, LK_XNU_NO_MEMORY, "XNU virtual memory window overflow"); return; }
    status = lk_xnu_load_with_tail(payload.kernel, payload.kernel_size, map, base, tail, boot);
    if (status) { blocked(boot, status, "XNU memory claim or load refused"); return; }
    boot->memory_size = window;
    boot->args = base + image.size;
    boot->adt = boot->args + LK_XNU_ADT_OFFSET;
    boot->stack_top = boot->args + LK_XNU_METADATA_SIZE;
    boot->ramdisk_size = payload.ramdisk_size;
    if (payload.ramdisk_size) {
        boot->ramdisk = boot->stack_top;
        memcpy((void *)(lk_uptr)boot->ramdisk, payload.ramdisk, payload.ramdisk_size);
    }
    if (tree(boot, &image, &profile, env, dram_base, payload.command_line, map)) {
        blocked(boot, LK_XNU_INVALID, "XNU Apple device tree construction failed"); return;
    }
    struct lk_xnu_args_input args_input = {
        .virtual_base = boot->virtual_base, .physical_base = base, .memory_size = window,
        .actual_memory_size = env->actual_ram, .top_of_kernel_data = base + boot->allocation_size,
        .adt_base = boot->adt, .adt_size = boot->adt_size, .command_line = payload.command_line,
        /* XNU's native vc console consumes Boot_Video directly. */
        .framebuffer = env->framebuffer,
    };
    if (lk_xnu_build_args(&args_input, (void *)(lk_uptr)boot->args)) {
        blocked(boot, LK_XNU_INVALID, "XNU boot_args construction failed"); return;
    }
    /* Sparse RAM already maps scanout. Reuse only that exact existing WB
     * identity block; never replace a RAM TTE with display/Device attributes.
     * If code/MMIO overlap the aperture, retain physical-only diagnostics. */
    if (env->trace) {
        struct lk_xnu_trace_config trace = *env->trace;
        trace.physical_only=0;
        trace.framebuffer_ram=profile.sparse_memory;
        trace.aperture=(struct lk_memory_range){base,window};
        if (!profile.trace_io || profile.trace_io(env->tree, &trace.io)) {
            blocked(boot, LK_XNU_HANDOFF_MISSING, "XNU early trace resources refused"); return;
        }
        void *sidecar=(void *)(lk_uptr)(boot->args+LK_XNU_TRACE_OFFSET);
        int trace_status=lk_xnu_trace_build(sidecar,&trace,map,
            (struct lk_memory_range){base,profile.sparse_memory ? boot->allocation_size:window},boot->stack_top);
        if(trace_status && profile.sparse_memory){
            trace.physical_only=1;trace.framebuffer_ram=0;
            trace_status=lk_xnu_trace_build(sidecar,&trace,map,
                (struct lk_memory_range){base,boot->allocation_size},boot->stack_top);
        }
        if(trace_status){blocked(boot,LK_XNU_HANDOFF_MISSING,"XNU early trace resources refused");return;}
    }
    if (profile.unavailable) { blocked(boot, LK_XNU_HANDOFF_MISSING, profile.unavailable); return; }
    if (!env->counter_frequency || !env->random_seed) {
        blocked(boot, LK_XNU_HANDOFF_MISSING, "XNU hardware timebase or random seed unavailable"); return;
    }
    if (env->boot_affinity != lk_xnu_arch_affinity() || lk_xnu_arch_check()) {
        blocked(boot, LK_XNU_UNSUPPORTED, "XNU ARM64 entry state or 16KiB granule unsupported"); return;
    }
    if (lk_smp_quiesce(env->smp)) {
        blocked(boot, LK_XNU_HANDOFF_MISSING, "XNU CPU_OFF not confirmed; boot blocked"); return;
    }
    boot->status = 0; boot->unavailable = 0; boot->ready = 1;
}
