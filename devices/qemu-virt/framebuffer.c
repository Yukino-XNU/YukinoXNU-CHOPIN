#include <lk/device.h>

int lk_device_framebuffer(const struct lk_fdt *tree, struct lk_framebuffer *framebuffer)
{
    return lk_simplefb_from_fdt(tree, framebuffer);
}
