#include <lk/gic.h>
#include <lk/probe.h>

int lk_gicr_find(const volatile void *mapping, lk_u64 size, lk_u64 mpidr, lk_u64 *offset)
{
    return lk_gicr_lookup(mapping, size, mpidr, lk_probe_read32, offset);
}
