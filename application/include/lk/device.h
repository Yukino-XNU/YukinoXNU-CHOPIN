#pragma once

#include <lk/memory_map.h>
#include <lk/fdt.h>
#include <lk/simplefb.h>

/* Device-defined planning policy. No physical memory is allocated or written.
 * On error usable_count is zero; other map fields must not be consumed.
 */
int lk_device_memory_discover(const struct lk_fdt *tree,
                              const struct lk_memory_range *extra, lk_u32 extra_count,
                              struct lk_memory_map *map);
/* A verified description of existing scanout; does not initialize display HW. */
int lk_device_framebuffer(const struct lk_fdt *tree, struct lk_framebuffer *framebuffer);
/* Firmware-specific, opt-in console zone. No reads/writes to physical RAM. */
int lk_device_persistent_console(const struct lk_fdt *tree, struct lk_memory_range *range);
/* Firmware-specific, opt-in PMSG zone (last ramoops zone). No RAM writes. */
int lk_device_persistent_pmsg(const struct lk_fdt *tree, struct lk_memory_range *range);
#if defined(LK_CHOPIN_MINIMAL_FB) || defined(LK_CHOPIN_NATIVE_XNU)
struct lk_fb_target {
    lk_u64 base;
    lk_u64 size;
    lk_u64 frame_size;
    lk_u64 frame_address;
    lk_u32 width;
    lk_u32 height;
    lk_u32 pitch;
    lk_u32 frame_index;
};
int lk_device_framebuffer_target(const struct lk_fdt *tree, struct lk_fb_target *target);
enum lk_fb_check_kind {
    LK_FB_CHECK_PASS = 0,
    LK_FB_CHECK_RESERVED_CONFLICT = 1,
    LK_FB_CHECK_MEMRESERVE_CONFLICT = 2,
    LK_FB_CHECK_INVALID_NODE = 3,
    LK_FB_CHECK_RANGE = 4,
    LK_FB_CHECK_FRAMEBUFFER_ABSENT = 5,
};
struct lk_fb_check_result {
    lk_u32 kind;
    lk_u32 result;
    lk_u64 conflict_base;
    lk_u64 conflict_size;
    lk_u32 entries;
    lk_u32 limit;
    char node[24];
};
int lk_device_framebuffer_check_write_detail(const struct lk_fdt *tree,
                                             const struct lk_fb_target *target,
                                             lk_u64 start, lk_u64 span,
                                             struct lk_fb_check_result *result);
int lk_device_framebuffer_check_write(const struct lk_fdt *tree, const struct lk_fb_target *target,
                                      lk_u64 start, lk_u64 span);
#endif
#ifdef LK_DIAGNOSTIC_DISPLAY
/* Device policy for adopting an initialized vendor scanout, after RAM planning.
 * Discovery reads controller state; present performs a bounded frame submission.
 */
int lk_device_framebuffer_handoff(const struct lk_fdt *tree, struct lk_framebuffer *framebuffer);
int lk_device_framebuffer_present(void);
#endif
