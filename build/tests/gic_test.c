#include <lk/gic.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned fault;
int lk_probe_read32(const volatile lk_u32 *address, lk_u32 *value)
{
    if (fault) return -1;
    *value = *address; return 0;
}
static void typer(unsigned char *data, unsigned offset, lk_u32 affinity, lk_u32 flags)
{
    memcpy(data + offset + 8, &flags, 4);
    memcpy(data + offset + 12, &affinity, 4);
}
int main(void)
{
    unsigned char *data = calloc(1, 0x80000); assert(data);
    lk_u64 offset = 0xfeed;
    typer(data, 0, 0, 2); /* GICv4 VLPIs occupy an extra two pages. */
    typer(data, 0x40000, 0x12000300, 16);
    assert(!lk_gicr_find(data, 0x60000, 0x1200000300ULL, &offset) && offset == 0x40000);
    offset = 0xfeed;
    assert(lk_gicr_find(data, 0x60000, 0x3400000300ULL, &offset) && offset == 0xfeed);
    assert(lk_gicr_find(data, 0x30000, 0, &offset)); /* Truncated VLPI frame. */
    typer(data, 0, 0x700, 0); typer(data, 0x20000, 0x800, 16);
    assert(!lk_gicr_find(data, 0x40000, 0x700, &offset) && !offset);
    assert(!lk_gicr_find(data, 0x40000, 0x800, &offset) && offset == 0x20000);
    fault = 1; offset = 0xfeed;
    assert(lk_gicr_find(data, 0x40000, 0x700, &offset) && offset == 0xfeed);
    assert(lk_gicr_find(NULL, 0x40000, 0, &offset));
    assert(lk_gicr_find(data, 0x40000, 0, NULL));
    assert(lk_gicr_find(data, 0x1ffff, 0, &offset));
    free(data);
    puts("GIC redistributors: full affinity, VLPI stride, bounded regions and MMIO refusal passed");
}
