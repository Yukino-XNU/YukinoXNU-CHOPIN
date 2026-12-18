#include <lk/xnu_abi.h>
#include <lk/xnu.h>
#include <lk/adt.h>
#include <lk/memory.h>

int lk_xnu_check_args(const struct lk_xnu_boot_args *args)
{
    if (!args || args->revision != 2 || args->version != 2 || args->machine_type || args->boot_flags ||
        !args->physical_base || !args->virtual_base ||
        ((args->physical_base | args->virtual_base) & (LK_XNU_BASE_ALIGN - 1)) ||
        !args->memory_size || (args->memory_size & (LK_XNU_PAGE_SIZE - 1)) ||
        args->memory_size > ~(lk_u64)0 - args->physical_base ||
        args->memory_size > ~(lk_u64)0 - args->virtual_base ||
        args->actual_memory_size < args->memory_size ||
        args->top_of_kernel_data <= args->physical_base ||
        args->top_of_kernel_data - args->physical_base > args->memory_size ||
        (args->top_of_kernel_data & (LK_XNU_PAGE_SIZE - 1)) ||
        args->device_tree < args->virtual_base || !args->device_tree_size ||
        args->device_tree_size > LK_ADT_MAX_SIZE || (args->device_tree_size & 3)) return -1;
    lk_u64 offset = args->device_tree - args->virtual_base;
    if (offset > args->top_of_kernel_data - args->physical_base ||
        args->device_tree_size > args->top_of_kernel_data - args->physical_base - offset ||
        (args->device_tree & 3)) return -1;
    lk_u32 end = 0;
    while (end < LK_XNU_COMMAND_LINE_SIZE && args->command_line[end]) {
        unsigned char ch = (unsigned char)args->command_line[end++];
        if (ch < 32 || ch > 126) return -1;
    }
    if (end == LK_XNU_COMMAND_LINE_SIZE) return -1;
    if (args->video.base) {
        const struct lk_xnu_video *v = &args->video;
        if (v->display != 1 || v->depth != 32 || !v->width || !v->height ||
            v->width > 16384 || v->height > 16384 || v->row_bytes < v->width * 4 ||
            (v->row_bytes & 3) || v->row_bytes > ~(lk_u64)0 / v->height ||
            v->row_bytes * v->height > ~(lk_u64)0 - v->base) return -1;
    } else if (args->video.display || args->video.row_bytes || args->video.width ||
               args->video.height || args->video.depth) return -1;
    return 0;
}

int lk_xnu_build_args(const struct lk_xnu_args_input *in, struct lk_xnu_boot_args *args)
{
    if (!args) return -1;
    memset(args, 0, sizeof(*args));
    if (!in || !in->command_line || in->adt_base < in->physical_base ||
        in->adt_base - in->physical_base > ~(lk_u64)0 - in->virtual_base) return -1;
    args->revision = args->version = 2;
    args->virtual_base = in->virtual_base; args->physical_base = in->physical_base;
    args->memory_size = in->memory_size; args->actual_memory_size = in->actual_memory_size;
    args->top_of_kernel_data = in->top_of_kernel_data;
    args->device_tree = in->virtual_base + (in->adt_base - in->physical_base);
    args->device_tree_size = in->adt_size;
    lk_u32 n = 0;
    while (n < LK_XNU_COMMAND_LINE_SIZE && in->command_line[n]) {
        args->command_line[n] = in->command_line[n]; ++n;
    }
    if (n == LK_XNU_COMMAND_LINE_SIZE) goto invalid;
    if (in->framebuffer) {
        const struct lk_framebuffer *fb = in->framebuffer;
        if (lk_simplefb_validate(fb)) goto invalid;
        /* Boot_Video describes native little-endian B,G,R,unused pixels.
         * Other layouts need a real XNU console driver, not a fake depth. */
        if (fb->format == LK_PIXEL_XRGB8888 || fb->format == LK_PIXEL_ARGB8888)
            args->video = (struct lk_xnu_video){fb->base, 1, fb->stride, fb->width, fb->height, 32};
    }
    if (!lk_xnu_check_args(args)) return 0;
invalid:
    memset(args, 0, sizeof(*args));
    return -1;
}
