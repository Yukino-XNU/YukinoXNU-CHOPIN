#include <lk/xnu_console.h>
#include <lk/xnu_trace.h>
#include <libsa/string.h>
#include <pexpert/device_tree.h>
#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static struct lk_framebuffer framebuffer;
static int prepared, ready, busy, ram_display, graphics;

int yukino_console_prepare(yukino_console_mapper map)
{
    if (prepared) return 1;
    DTEntry node; const void *value; unsigned size;
    struct lk_framebuffer fb = {0};
    if (SecureDTLookupEntry(NULL, "/yukino-framebuffer", &node) != kSuccess) return 0;
    if (!map || SecureDTGetProperty(node, "reg", &value, &size) != kSuccess || size != 16) return -1;
    memcpy(&fb.base, value, 8); memcpy(&fb.size, (const char *)value + 8, 8);
    const char *names[] = {"width", "height", "stride", "format"};
    lk_u32 fields[4];
    for (unsigned i = 0; i < 4; ++i) {
        if (SecureDTGetProperty(node, names[i], &value, &size) != kSuccess || size != 4) return -1;
        memcpy(&fields[i], value, 4);
    }
    fb.width = fields[0]; fb.height = fields[1]; fb.stride = fields[2]; fb.format = fields[3];
    /* Native vc's 32-bit path requires little-endian B,G,R,unused. */
    if (lk_simplefb_validate(&fb) ||
        (fb.format != LK_PIXEL_XRGB8888 && fb.format != LK_PIXEL_ARGB8888)) return -1;
    if(SecureDTGetProperty(node,"compatible",&value,&size)==kSuccess &&
       size==sizeof("yukino,ram-framebuffer") && !memcmp(value,"yukino,ram-framebuffer",size))
        ram_display=1; /* Test fixture: a reserved RAM canvas, no panel MMIO. */
    if(!ram_display && yukino_display_prepare(map))return -1;
    framebuffer = fb;
    prepared = 1;
    return 1;
}

int yukino_console_activate(void)
{
    if (ready) return 1;
    if (!prepared) return 0;
    yukino_trace_stage(0x30);
    if (!ram_display && yukino_display_activate(&framebuffer)) return -1;
    ready = 1;
    return 1;
}

int yukino_console_ready(void)
{
    return ready;
}

int yukino_console_present(void)
{
    if (!ready) return 0; /* Ordinary continuously scanned framebuffer. */
    if (__atomic_exchange_n(&busy,1,__ATOMIC_ACQUIRE)) return -1;
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
    int status = ram_display ? 0:yukino_display_present();
    __atomic_store_n(&busy,0,__ATOMIC_RELEASE);
    return status;
}

int yukino_console_framebuffer(struct lk_framebuffer *fb)
{if(!ready || !fb)return -1;*fb=framebuffer;return 0;}
int yukino_console_graphics_active(void)
{return __atomic_load_n(&graphics,__ATOMIC_ACQUIRE);}
void yukino_console_set_graphics(int active)
{__atomic_store_n(&graphics,active!=0,__ATOMIC_RELEASE);}
int yukino_console_tee_serial(void)
{return ram_display && ready;}
#if defined(__clang__)
#pragma clang attribute pop
#endif
