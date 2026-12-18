#pragma once
#include <lk/xnu.h>
int mt6985_xnu_trace_io(const struct lk_fdt *, struct lk_memory_range *)
    __attribute__((visibility("hidden")));
int mt6985_xnu_describe(struct lk_adt_writer *, const struct lk_xnu_environment *)
    __attribute__((visibility("hidden")));
int mt6985_xnu_resources(const struct lk_fdt *, struct lk_xnu_io *)
    __attribute__((visibility("hidden")));
