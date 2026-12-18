#pragma once

#include <lk/types.h>

enum lk_stage {
    LK_STAGE_ENTERED = 1,
    LK_STAGE_WAITING_FOR_LOADER = 2,
    LK_STAGE_EXCEPTION = 3,
    LK_STAGE_MENU = 4,
    LK_STAGE_PREPARING_XNU = 5,
    LK_STAGE_XNU = 6,
};

/* Diagnostic record for the debugger, not Apple's boot_args ABI. */
struct lk_boot_status {
    lk_u64 magic;
    lk_u64 stage;
    lk_u64 args[4];
    lk_u64 exception_level;
    lk_u64 sctlr;
    lk_u64 image_base;
    lk_u64 image_size;
    lk_u64 esr;
    lk_u64 elr;
    lk_u64 far;
    lk_u64 fdt_status;
    lk_u64 fdt_size;
    lk_u64 initrd_start;
    lk_u64 initrd_end;
    lk_u64 memory_status;
    lk_u64 ram_bytes;
    lk_u64 usable_bytes;
    lk_u64 reserved_ranges;
    lk_u64 dynamic_requests;
    lk_u64 candidate_base; /* Claimed XNU image allocation, zero until loaded. */
    lk_u64 candidate_size;
    /* 0: not attempted, 1: attached, 2: absent, 3: refused, 4: refresh failed. */
    lk_u64 framebuffer_status;
};

extern volatile struct lk_boot_status lk_boot_status __attribute__((visibility("hidden")));

_Noreturn void lk_main(lk_u64 x0, lk_u64 x1, lk_u64 x2, lk_u64 x3,
                      lk_u64 exception_level, lk_u64 sctlr);
_Noreturn void lk_exception(lk_u64 esr, lk_u64 elr, lk_u64 far);
