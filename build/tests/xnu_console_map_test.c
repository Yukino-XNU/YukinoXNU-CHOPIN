/* Model only the XNU page-table allocator/address helpers. The function under
 * test is taken verbatim from the maintained XNU patch by test_xnu_linux.py. */
#define _POSIX_C_SOURCE 200112L
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
typedef uintptr_t vm_offset_t;
typedef uint64_t tt_entry_t;
typedef uint64_t pt_entry_t;
#define TRUE true
#define VM_MIN_KERNEL_ADDRESS UINT64_C(0xfffffe0000000000)
#define ARM_PGBYTES 16384
#define ARM_PGMASK (ARM_PGBYTES - 1)
#define ARM_TT_L2_SIZE UINT64_C(0x2000000)
#define ARM_TT_L1_SHIFT 36
#define ARM_TT_L2_SHIFT 25
#define ARM_TT_L3_SHIFT 14
#ifndef ROOT_INDEX_MASK
#define ROOT_INDEX_MASK 2047
#endif
#define ARM_TT_L1_INDEX_MASK ((uint64_t)ROOT_INDEX_MASK << ARM_TT_L1_SHIFT)
#define ARM_TT_L2_INDEX_MASK (UINT64_C(2047) << ARM_TT_L2_SHIFT)
#define ARM_TT_L3_INDEX_MASK (UINT64_C(2047) << ARM_TT_L3_SHIFT)
#define ARM_TTE_TABLE_MASK UINT64_C(0x0000ffffffffc000)
#define ARM_TTE_EMPTY 0
#define ARM_TTE_VALID 1
#define ARM_TTE_TYPE_MASK 2
#define ARM_TTE_TYPE_TABLE 2
#define ARM_TTE_TABLE_AP_USER_NA 1
#define ARM_TTE_TABLE_AP(x) ((uint64_t)(x) << 61)
#define ARM_DYNAMIC_TABLE_XN (UINT64_C(3) << 59)
#define ARM_PTE_EMPTY 0
#define ARM_PTE_TYPE_VALID 3
#define ARM_PTE_AP(x) ((x) << 6)
#define AP_RWNA 0
#define ARM_PTE_SH(x) ((x) << 8)
#define SH_OUTER_MEMORY 2
#define ARM_PTE_AF (UINT64_C(1) << 10)
#define ARM_PTE_PNX (UINT64_C(1) << 53)
#define ARM_PTE_NX (UINT64_C(1) << 54)
#define ARM_PTE_ATTRINDX(x) ((uint64_t)(x) << 2)
#define CACHE_ATTRINDX_WRITECOMB 1
#define CACHE_ATTRINDX_DISABLE 3
static tt_entry_t cpu_tte[2048];
static vm_offset_t gVirtBase = VM_MIN_KERNEL_ADDRESS + 2 * ARM_TT_L2_SIZE;
static unsigned allocations;
static void *pages[32];
static vm_offset_t alloc_ptpage(bool map_static)
{
    assert(map_static && allocations < 32);
    void *page;
    assert(!posix_memalign(&page, ARM_PGBYTES, ARM_PGBYTES));
    pages[allocations++] = page;
    return (uintptr_t)page;
}
static uintptr_t kvtophys(uintptr_t p) { return p; }
static uintptr_t phystokv(uintptr_t p) { return p; }
static void bzero(void *p, size_t n) { memset(p, 0, n); }
static void init_ptpages(tt_entry_t *root, uintptr_t start, uintptr_t end, bool map_static, uint64_t attrs)
{
    assert(end > start && (start >> 36) == ((end - 1) >> 36));
    tt_entry_t *slot = root + ((start & ARM_TT_L1_INDEX_MASK) >> 36);
    if (!*slot) {
        uintptr_t page = alloc_ptpage(map_static);
        bzero((void *)page, ARM_PGBYTES);
        *slot = page | 3 | attrs;
    }
}
/* mapping implementation */
static uint64_t translate(uintptr_t va)
{
    uint64_t l1 = cpu_tte[(va & ARM_TT_L1_INDEX_MASK) >> 36];
    uint64_t *l2 = (void *)(uintptr_t)(l1 & ARM_TTE_TABLE_MASK);
    uint64_t *l3 = (void *)(uintptr_t)(l2[(va & ARM_TT_L2_INDEX_MASK) >> 25] & ARM_TTE_TABLE_MASK);
    return l3[(va & ARM_TT_L3_INDEX_MASK) >> 14];
}
int main(int argc, char **argv)
{
    (void)argc;
    const uint64_t pa = UINT64_C(0x1fe612000), size = 13234560;
    uintptr_t first = VM_MIN_KERNEL_ADDRESS + ARM_TT_L2_SIZE;
    if (!strcmp(argv[1], "collision")) {
        init_ptpages(cpu_tte, first, first + 1, true, 0);
        uint64_t *l2 = (void *)(uintptr_t)(cpu_tte[(first & ARM_TT_L1_INDEX_MASK) >> 36] & ARM_TTE_TABLE_MASK);
        l2[(first & ARM_TT_L2_INDEX_MASK) >> 25] = UINT64_C(0x40000001); /* Existing RAM block. */
        assert(!yukino_console_map(pa, size, 1));
        assert(l2[(first & ARM_TT_L2_INDEX_MASK) >> 25] == UINT64_C(0x40000001));
    } else {
        assert(!yukino_console_map(0, size, 1));
        assert(!yukino_console_map(pa, 0, 1));
        assert(!yukino_console_map(UINT64_MAX - 20, 100, 1));
        assert(!yukino_console_map(pa, ARM_TT_L2_SIZE + 1, 1));
        assert(allocations == 0);
        uintptr_t va = (uintptr_t)yukino_console_map(pa, size, 1);
        assert(va == first + (pa & ARM_PGMASK));
        uint64_t pte = translate(va);
        assert((pte & ARM_TTE_TABLE_MASK) == (pa & ~((uint64_t)ARM_PGMASK)));
        assert((pte & (ARM_PTE_PNX | ARM_PTE_NX)) == (ARM_PTE_PNX | ARM_PTE_NX));
        assert(((pte >> 2) & 7) == CACHE_ATTRINDX_WRITECOMB);
        assert((translate(va + size - 1) & ARM_TTE_TABLE_MASK) == ((pa + size - 1) & ~((uint64_t)ARM_PGMASK)));
        uintptr_t io = (uintptr_t)yukino_console_map(0x14402000, 0x1000, 0);
        assert(io > va && (translate(io) & ARM_TTE_TABLE_MASK) == 0x14400000);
        assert(((translate(io) >> 2) & 7) == CACHE_ATTRINDX_DISABLE);
        assert(translate(va) == pte && allocations == 2); /* One L2 + one L3, no overwrites. */
        uintptr_t after = (io & ~((uintptr_t)ARM_PGMASK)) + ARM_PGBYTES;
        assert(translate(after) == 0); /* The surrounding physical blocks are not exposed. */
        assert(!yukino_console_map(pa, gVirtBase - after + 1, 1));
    }
    for (unsigned i = 0; i < allocations; ++i) free(pages[i]);
    puts("XNU final console page-table model passed");
    return 0;
}
