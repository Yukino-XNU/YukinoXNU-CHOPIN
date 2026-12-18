#pragma once
#include <lk/fdt.h>
#include <lk/types.h>

#define PSCI_VERSION 0x84000000u
#define PSCI_FEATURES 0x84000002u
#define PSCI_CPU_OFF 0x84000002u
#define PSCI_CPU_ON 0xC4000003u
#define PSCI_AFFINITY_INFO 0xC4000004u

struct lk_psci_info {
    lk_u32 cpus;
    lk_u64 mpidr[8];
    lk_u32 conduit;   /* 0=unknown,1=smc,2=hvc */
    lk_u32 compatible_10;
};
struct lk_psci_query {
    lk_u64 version, features, cpu_on_args[3];
    int conduit;
};
typedef lk_u64 (*lk_psci_call)(void *ctx, lk_u32 function, lk_u64 a1, lk_u64 a2, lk_u64 a3);
int lk_psci_runtime_parse(const struct lk_fdt *tree, struct lk_psci_info *out);
int lk_psci_query_version(const struct lk_psci_info *in, lk_psci_call call,
                          void *ctx, struct lk_psci_query *out);
int lk_psci_prepare_cpu_on(const struct lk_psci_info *in, lk_u32 cpu_index,
                           lk_u64 entry, lk_u64 context_id, lk_u64 *args);
