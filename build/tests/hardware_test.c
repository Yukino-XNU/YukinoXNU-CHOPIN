#include <assert.h>
#include <stdio.h>
#include <lk/hardware.h>
#include <lk/probe.h>

static struct lk_hardware_layout layout;
static lk_u32 regs[10], reads, first_pass;
static lk_u64 dsu, fault_address;
static int fault, cpu_fault, unstable;

static void setup(void)
{
    layout = (struct lk_hardware_layout){
        .cpu_kind = LK_HW_CPU_DSU110, .dram_kind = LK_HW_DRAM_MTK_EMI_V2,
        .emi_count = 1, .emi = {{.central = 0x10219000,
            .channels = {0x10235000, 0x10245000, 0x10255000, 0x10265000}}},
    };
    regs[0] = 0x200; /* One controller with four channels. */
    for (unsigned int i = 1; i < 10; ++i) regs[i] = 0x00880001; /* 2x2GiB ranks. */
    reads = 0; first_pass = 5; dsu = 0x277; fault_address = 0;
    fault = cpu_fault = unstable = 0;
}

static void two_controllers(void)
{
    setup();
    layout.emi_count = 2;
    layout.emi[0].channels[2] = layout.emi[0].channels[3] = 0;
    layout.emi[1] = (struct lk_emi_layout){.central = 0x1021d000,
        .channels = {0x10255000, 0x10265000}};
    regs[0] = regs[5] = 0x100; /* Two channels per physical controller. */
    first_pass = 6;
}

static int read32(lk_u64 address, lk_u32 *value, void *context)
{
    assert(context == regs); ++reads;
    if (fault || address == fault_address) return -1;
    for (unsigned int controller = 0; controller < layout.emi_count; ++controller) {
        for (unsigned int item = 0; item < 5; ++item) {
            lk_u64 wanted = item ? layout.emi[controller].channels[item - 1] : layout.emi[controller].central;
            if (wanted && wanted == address) {
                *value = regs[controller * 5 + item];
                if (unstable && reads > first_pass) *value ^= 1;
                return 0;
            }
        }
    }
    assert(!"read outside configured register map");
    return -1;
}

static int read_dsu(lk_u64 *value, void *context)
{
    assert(context == regs);
    if (cpu_fault) return -1;
    *value = dsu;
    return 0;
}
void lk_platform_hardware_layout(struct lk_hardware_layout *out) { *out = layout; }
int lk_probe_read32(const volatile lk_u32 *address, lk_u32 *value)
{ return read32((lk_uptr)address, value, regs); }
int lk_probe_dsu110(lk_u64 *value) { return read_dsu(value, regs); }

int main(void)
{
    struct lk_hardware_info info;
    struct lk_hardware_io io = {read32, read_dsu, regs};
    setup(); lk_hardware_detect(&layout, &io, &info);
    assert(!info.cpu_status && info.cores == 8 && info.pes == 8);
    assert(!info.dram_status && info.dram.bytes == 16ULL * 1024 * 1024 * 1024 &&
           info.dram.controllers == 1 && info.dram.channels == 4 && info.dram.ranks == 2 && reads == 10);
    setup(); lk_hardware_probe(&info); assert(!info.cpu_status && !info.dram_status);
    two_controllers(); lk_hardware_detect(&layout, &io, &info);
    assert(!info.dram_status && info.dram.controllers == 2 && info.dram.channels == 4 &&
           info.dram.bytes == 16ULL * 1024 * 1024 * 1024 && reads == 12);
    /* Sum the actual ranks of both controllers; never just double EMI0. */
    two_controllers(); regs[6] = regs[7] = 0x00440001;
    lk_hardware_detect(&layout, &io, &info);
    assert(!info.dram_status && info.dram.bytes == 12ULL * 1024 * 1024 * 1024);
    two_controllers(); regs[5] = 0x1000; regs[6] = 0x00040000;
    lk_hardware_detect(&layout, &io, &info);
    assert(!info.dram_status && info.dram.channels == 3 && info.dram.bytes == 9ULL * 1024 * 1024 * 1024);
    two_controllers(); fault_address = layout.emi[1].channels[1];
    lk_hardware_detect(&layout, &io, &info); assert(info.dram_status && !info.dram.bytes);
    two_controllers(); layout.emi[1].channels[1] = layout.emi[0].channels[0];
    lk_hardware_detect(&layout, &io, &info); assert(info.dram_status && !info.dram.bytes);
    two_controllers(); layout.emi[1].central = layout.emi[0].central;
    lk_hardware_detect(&layout, &io, &info); assert(info.dram_status && !info.dram.bytes);
    two_controllers(); unstable = 1;
    lk_hardware_detect(&layout, &io, &info); assert(info.dram_status && !info.dram.bytes);
    setup(); regs[0] = 0x100; regs[1] = 0x00040000; regs[2] = 0x00080000;
    lk_hardware_detect(&layout, &io, &info);
    assert(!info.dram_status && info.dram.channels == 2 && info.dram.ranks == 1 &&
           info.dram.bytes == 3ULL * 1024 * 1024 * 1024);
    setup(); regs[0] = 0x1000; regs[1] = 0x00000100;
    lk_hardware_detect(&layout, &io, &info); assert(!info.dram_status && info.dram.bytes == 4ULL * 1024 * 1024 * 1024);
    setup(); regs[0] = 0x1000; regs[1] = 2; /* 13 row,9 col,8 banks,32-bit geometry. */
    lk_hardware_detect(&layout, &io, &info); assert(!info.dram_status && info.dram.bytes == 128ULL * 1024 * 1024);
    regs[1] |= 1U << 10; lk_hardware_detect(&layout, &io, &info); assert(info.dram.bytes == 256ULL * 1024 * 1024);
    regs[1] = 2 | (1U << 24); lk_hardware_detect(&layout, &io, &info); assert(info.dram.bytes == 64ULL * 1024 * 1024);
    setup(); fault = 1; lk_hardware_detect(&layout, &io, &info);
    assert(!info.cpu_status && info.dram_status && !info.dram.bytes);
    setup(); cpu_fault = 1; lk_hardware_detect(&layout, &io, &info);
    assert(info.cpu_status && !info.cores && !info.dram_status);
    setup(); regs[0] = 0x300; lk_hardware_detect(&layout, &io, &info); assert(info.dram_status);
    setup(); regs[3] = ~(lk_u32)0; lk_hardware_detect(&layout, &io, &info); assert(info.dram_status);
    setup(); layout.emi_count = 0; lk_hardware_detect(&layout, &io, &info); assert(info.dram_status && !reads);
    setup(); layout.emi_count = 3; lk_hardware_detect(&layout, &io, &info); assert(info.dram_status && !reads);
    setup(); layout = (struct lk_hardware_layout){0}; lk_hardware_detect(&layout, &io, &info);
    assert(info.cpu_status && info.dram_status && !info.cores && !info.dram.bytes && !reads);
    puts("Hardware inventory: multiple EMI controllers, asymmetric ranks, stable/read-only sampling and independent unknown results passed");
    return 0;
}
