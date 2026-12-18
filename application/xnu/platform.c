#include <lk/xnu.h>
#include <lk/adt.h>
#include <lk/memory.h>

static int overlap(struct lk_memory_range a, struct lk_memory_range b)
{
    return a.base < b.base + b.size && b.base < a.base + a.size;
}
/* These are Apple ADT bus tuples, all little endian and 64-bit. The physical
 * resources are supplied and validated by each platform, not invented here. */
int lk_xnu_write_io(struct lk_adt_writer *w, const struct lk_xnu_io *io)
{
    if (!w || !io || !io->soc.base || !io->soc.size ||
        io->gicd.size < 0x10000 || io->gicr.size < 0x20000 ||
        io->soc.size > ~(lk_u64)0 - io->soc.base ||
        !lk_memory_range_contains(&io->soc, &io->gicd) ||
        !lk_memory_range_contains(&io->soc, &io->gicr) ||
        overlap(io->gicd, io->gicr) ||
        (io->pl011.size && (io->pl011.size < 0x1000 ||
                           !lk_memory_range_contains(&io->soc, &io->pl011) ||
                           overlap(io->pl011, io->gicd) || overlap(io->pl011, io->gicr)))) return -1;
    unsigned char ranges[24], gic[32];
    const lk_u64 values[] = {0, io->soc.base, io->soc.size,
        io->gicd.base - io->soc.base, io->gicd.size,
        io->gicr.base - io->soc.base, io->gicr.size};
    for (lk_u32 i = 0; i < 7; ++i)
        for (lk_u32 j = 0; j < 8; ++j)
            (i < 3 ? ranges : gic)[(i < 3 ? i : i - 3) * 8 + j] = values[i] >> (j * 8);
    if (lk_adt_begin(w, "arm-io") || lk_adt_string(w, "device_type", "soc") ||
        lk_adt_property(w, "ranges", ranges, sizeof(ranges)) ||
        lk_adt_begin(w, "gic") || lk_adt_string(w, "compatible", "arm,gic-v3") ||
        lk_adt_property(w, "reg", gic, sizeof(gic)) || lk_adt_end(w)) return -1;
    if (io->pl011.size && (lk_adt_begin(w, "uart0") ||
        lk_adt_string(w, "compatible", "arm,pl011") ||
        lk_adt_u64_pair(w, "reg", io->pl011.base - io->soc.base, io->pl011.size) || lk_adt_end(w))) return -1;
    if(io->framebuffer){
        const struct lk_framebuffer *fb=io->framebuffer;
        if(lk_simplefb_validate(fb) || !io->display_dpi || io->display_dpi>1000 ||
           lk_adt_begin(w,"disp0") || lk_adt_string(w,"compatible","yukino,framebuffer") ||
           lk_adt_string(w,"device_type","display-subsystem") ||
           lk_adt_property(w,"canvas-width",&fb->width,4) ||
           lk_adt_property(w,"canvas-height",&fb->height,4) ||
           lk_adt_property(w,"display-dpi",&io->display_dpi,4) || lk_adt_end(w))return -1;
    }
    return lk_adt_end(w);
}
