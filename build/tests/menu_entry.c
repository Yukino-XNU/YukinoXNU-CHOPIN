#include <lk/boot.h>
#include <lk/log.h>
#include <lk/memu.h>
#include <lk/xnu.h>
#include <lk/memory.h>

/* QEMU-only executable Mach-O fixture. This is not an XNU kernel or a phone
 * memory map. Exercise copying ARM instructions, BSS, preparation order and
 * real UART selection without permitting any phone handoff. */
extern unsigned char __image_start[] __attribute__((visibility("hidden")));
extern unsigned char __image_end[] __attribute__((visibility("hidden")));
volatile struct lk_boot_status lk_boot_status;
static unsigned char payload[1024];
static struct lk_memory_map map;
static struct lk_xnu_boot loaded;
static struct lk_memu menu;
static lk_u64 usable_after_load;

static void put32(unsigned char *p, lk_u32 value)
{
    for (lk_u32 i = 0; i < 4; ++i) p[i] = (unsigned char)(value >> (i * 8));
}
static void put64(unsigned char *p, lk_u64 value)
{
    put32(p, (lk_u32)value); put32(p + 4, (lk_u32)(value >> 32));
}
static _Noreturn void failed(void)
{
    lk_puts("YukinoXNU: menu fixture FAILED\n");
    for (;;) __asm__ volatile("wfe");
}
static _Noreturn void selected(void *context)
{
    if (context != &loaded || map.total_usable != usable_after_load ||
        loaded.status || !menu.committed) failed();
    lk_u64 (*entry)(void) = (void *)(lk_uptr)loaded.entry;
    /* Real branch to the staged instruction buffer, not a host callback stub. */
    if (entry() != 0x6985) failed();
    lk_puts("YukinoXNU: prepared kernel fixture entered\n");
    lk_puts("YukinoXNU: menu fixture checks passed\n");
    for (;;) __asm__ volatile("wfe");
}

_Noreturn void lk_main(lk_u64 x0, lk_u64 x1, lk_u64 x2, lk_u64 x3, lk_u64 level, lk_u64 sctlr)
{
    (void)x0; (void)x1; (void)x2; (void)x3;
    lk_log_init();
    if (sctlr & 5) failed();
    lk_puts("YukinoXNU: menu fixture EL"); lk_putdec(level); lk_puts("\n");
    const lk_u64 va = 0xfffffff000000000ULL;
    put32(payload, 0xfeedfacf); put32(payload + 4, 0x0100000c); put32(payload + 12, 2);
    put32(payload + 16, 2); put32(payload + 20, 360);
    put32(payload + 32, 0x19); put32(payload + 36, 72);
    put64(payload + 56, va); put64(payload + 64, LK_XNU_PAGE_SIZE);
    put64(payload + 80, sizeof(payload)); put32(payload + 88, 5); put32(payload + 92, 5);
    put32(payload + 104, 5); put32(payload + 108, 288);
    put32(payload + 112, 6); put32(payload + 116, 68); put64(payload + 376, va + 800);
    put32(payload + 800, 0xd28d30a0); /* mov x0, #0x6985 */
    put32(payload + 804, 0xd65f03c0); /* ret */
    map.banks[0] = (struct lk_memory_range){0x40000000, 128 * 1024 * 1024}; map.bank_count = 1;
    map.reserved[0] = (struct lk_memory_range){(lk_uptr)__image_start,
        (lk_uptr)__image_end - (lk_uptr)__image_start}; map.reserved_count = 1;
    if (lk_memory_finalize(&map) || lk_xnu_load(payload, sizeof(payload), &map, 0x42000000, &loaded)) failed();
    const unsigned char *copied = (const void *)0x42000000;
    const unsigned char *expected = payload;
    /* Keep the synthetic physical constant out of a compiler-generated
     * link-time pointer difference; raw Image has no relocation service. */
    __asm__ volatile("" : "+r"(copied), "+r"(expected));
    for (lk_u32 i = 0; i < sizeof(payload); ++i) if (copied[i] != expected[i]) failed();
    const unsigned char *zero = (const void *)(0x42000000 + sizeof(payload));
    for (lk_u32 i = sizeof(payload); i < LK_XNU_PAGE_SIZE; ++i) if (*zero++) failed();
    __asm__ volatile("dsb sy; ic iallu; dsb sy; isb" ::: "memory");
    usable_after_load = map.total_usable;
    lk_puts("YukinoXNU: kernel fixture prepared before menu\n");
    static struct lk_memu_entry entries[2];
    entries[0].name = "Unavailable fixture"; entries[0].unavailable = "missing ADT";
    entries[1].name = "Prepared fixture"; entries[1].boot = selected; entries[1].context = &loaded;
    if (lk_memu_open(&menu, entries, 2)) failed();
    lk_memu_run(&menu);
}
