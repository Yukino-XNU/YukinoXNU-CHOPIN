/* SPDX-License-Identifier: GPL-2.0-only
 * Phase M3: YukinoMali IOService & YukinoMaliUserClient — NativeMali ABI v2 (13 selectors).
 */
#include <lk/xnu_surface.h>
#if defined(YUKINO_EXPERIMENTAL_CLANG)
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <stddef.h>

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

extern "C" {
extern int chopin_is_qemu;
extern uint64_t kvtophys(unsigned long va);
extern vm_offset_t phystokv(uint64_t pa);
void yukino_mali_dc_clean(const void *ptr, size_t len);
int yukino_mali_as_alloc(void);
int yukino_mali_as_setup(uint32_t as_id, uint64_t pa_l0);
int yukino_mali_as_flush(uint32_t as_id);
void yukino_mali_as_free(uint32_t as_id);
struct yukino_mali_fault { uint32_t jst, mf; uint64_t fa; };
void yukino_mali_mark_cpu_clean(void);
int yukino_mali_wait_fence(uint32_t as_id, uint64_t fence, uint32_t timeout_us,
                           struct yukino_mali_fault *fl);
int yukino_mali_submit(uint32_t as_id, uint32_t js_slot, uint64_t jc_va,
                       uint64_t wait_fence, uint32_t timeout_us,
                       uint64_t *out_fence, struct yukino_mali_fault *fl);
struct yukino_mali_hw_info {
    uint32_t gpu_id, l2_features, core_features, tiler_features;
    uint32_t mem_features, mmu_features, as_present, js_present, afbc_features;
    uint32_t thread_max_threads, thread_max_workgroup_size, thread_max_barrier_size;
    uint32_t thread_features, thread_tls_alloc;
    uint32_t texture_features[4], js_features[3];
    uint64_t shader_present, tiler_present, l2_present;
};
int yukino_mali_read_hw_info(struct yukino_mali_hw_info *out);
}

enum {
    NativeMaliAbiVersion = 2, NativeMaliAbiVersionV1 = 1,
    NativeMaliMethodQuery = 1, NativeMaliMethodGetDeviceInfo = 2,
    NativeMaliMethodBoAlloc = 3, NativeMaliMethodBoMap = 4, NativeMaliMethodBoFree = 5,
    NativeMaliMethodBoCpuMap = 6, NativeMaliMethodBoCpuUnmap = 7,
    NativeMaliMethodSubmit = 8, NativeMaliMethodWaitFence = 9,
    NativeMaliMethodGetStatus = 10, NativeMaliMethodReset = 11,
    NativeMaliMethodBoImportHost = 12, NativeMaliMethodBoSync = 13,
    NativeMaliAbiPageBytes = 4096, NativeMaliAbiMaxBoBytesShift = 27,
    NativeMaliAbiJobChainAlign = 64, NativeMaliAbiPageShift = 12,
    NativeMaliAbiDeviceInfoV1Bytes = 64, NativeMaliAbiDeviceInfoBytes = 112,
    NativeMaliDeviceNonCoherent = 1,
    NativeMaliAbiVmOpMap = 1u << 0, NativeMaliAbiVmOpUnmap = 1u << 1,
    NativeMaliBoRead = 1u << 0, NativeMaliBoWrite = 1u << 1,
    NativeMaliBoSyncClean = 1, NativeMaliBoSyncInvalidate = 2, NativeMaliBoSyncCleanInvalidate = 3
};
#define NATIVE_MALI_ABI_MAX_BO_BYTES (1ULL << NativeMaliAbiMaxBoBytesShift)

struct NativeMaliAbiQuery { uint32_t abi_version, input_bits, output_bits, flags; uint64_t max_bo_bytes; };
struct NativeMaliAbiDeviceInfo {
    uint32_t gpu_id, shader_present_lo, shader_present_hi, tiler_present_lo, tiler_present_hi;
    uint32_t thread_max_threads, max_workgroup_size, max_barrier_size;
    uint32_t l2_features, core_features, tiler_features, flags;
    uint64_t va_start, va_size;
    uint32_t mem_features, mmu_features, afbc_features, texture_features[4];
    uint32_t max_tasks_per_core, registers_per_core, tls_instances_per_core;
    uint32_t pgsize_shift, vm_op_flags;
};
struct NativeMaliAbiBoAlloc { uint64_t bytes; };
struct NativeMaliAbiBoAllocReply { uint64_t handle; };
struct NativeMaliAbiBoMap { uint64_t handle, iova; uint32_t permissions, reserved; };
struct NativeMaliAbiBoMapReply { uint64_t iova; };
struct NativeMaliAbiBoFree { uint64_t handle; };
struct NativeMaliAbiBoCpuMap { uint64_t handle; };
struct NativeMaliAbiBoCpuMapReply { uint32_t token, reserved; uint64_t bytes; };
struct NativeMaliAbiBoCpuUnmap { uint64_t handle; uint32_t token, reserved; };
struct NativeMaliAbiSubmit { uint64_t job_chain, wait_fence, wait_timeout_ns; uint32_t flags, reserved; };
struct NativeMaliAbiSubmitReply { uint64_t fence; };
struct NativeMaliAbiWaitFence { uint64_t fence, timeout_ns; };
struct NativeMaliAbiStatus { uint64_t faults, resets; };
struct NativeMaliAbiBoImportHost { uint64_t address, bytes; uint32_t flags, reserved; };
struct NativeMaliAbiBoImportHostReply { uint64_t handle; };
struct NativeMaliAbiBoSync { uint64_t handle, offset, bytes; uint32_t op, reserved; };

static_assert(sizeof(NativeMaliAbiQuery) == 24, "Query");
static_assert(sizeof(NativeMaliAbiDeviceInfo) == 112, "DeviceInfo");
static_assert(offsetof(NativeMaliAbiDeviceInfo, mem_features) == 64, "DeviceInfo v1");
static_assert(sizeof(NativeMaliAbiBoAlloc) == 8, "BoAlloc");
static_assert(sizeof(NativeMaliAbiBoAllocReply) == 8, "BoAllocReply");
static_assert(sizeof(NativeMaliAbiBoMap) == 24, "BoMap");
static_assert(sizeof(NativeMaliAbiBoMapReply) == 8, "BoMapReply");
static_assert(sizeof(NativeMaliAbiBoFree) == 8, "BoFree");
static_assert(sizeof(NativeMaliAbiBoCpuMap) == 8, "BoCpuMap");
static_assert(sizeof(NativeMaliAbiBoCpuMapReply) == 16, "BoCpuMapReply");
static_assert(sizeof(NativeMaliAbiBoCpuUnmap) == 16, "BoCpuUnmap");
static_assert(sizeof(NativeMaliAbiSubmit) == 32, "Submit");
static_assert(sizeof(NativeMaliAbiSubmitReply) == 8, "SubmitReply");
static_assert(sizeof(NativeMaliAbiWaitFence) == 16, "WaitFence");
static_assert(sizeof(NativeMaliAbiStatus) == 16, "Status");
static_assert(sizeof(NativeMaliAbiBoImportHost) == 24, "BoImportHost");
static_assert(sizeof(NativeMaliAbiBoImportHostReply) == 8, "BoImportHostReply");
static_assert(sizeof(NativeMaliAbiBoSync) == 32, "BoSync");

#define MALI_UC_MAX_BO      2048U
#define MALI_UC_VA_START    0x00200000ULL /* 2 MiB */
#define MALI_UC_VA_SIZE     0x7FE00000ULL /* ~2 GiB (L1[0..1], 1024 L2 entries) */
#define MALI_UC_VA_LIMIT    (MALI_UC_VA_START + MALI_UC_VA_SIZE)
#define MALI_UC_L3_GROUPS   256U          /* 256 * 4 = 1024 L2 entries */
#define MALI_PTE_TBL        ((1ULL << 10) | 3ULL)

struct mali_bo_slot {
    IOMemoryDescriptor *md;
    uint64_t gpu_va;
    uint64_t bytes;
    uint64_t alloc_bytes;
    uint32_t perms;
    uint8_t in_use;
    uint8_t mapped;
    uint8_t cpu_mapped;
    uint8_t is_host_import;
};

static volatile uint32_t g_mali_service_reg;
static uint64_t g_mali_resets;
static mali_bo_slot s_uc_bos[7][MALI_UC_MAX_BO];
static IOBufferMemoryDescriptor *s_uc_l3_desc[7][MALI_UC_L3_GROUPS];

static __attribute__((noinline)) void mali_dc_civac(const void *ptr, size_t len)
{
    uintptr_t a = (uintptr_t)ptr & ~63UL;
    uintptr_t e = ((uintptr_t)ptr + len + 63UL) & ~63UL;
    for (; a < e; a += 64UL)
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static __attribute__((noinline)) uint8_t *mali_bo_kva(const mali_bo_slot *bo)
{
    return !bo->is_host_import ? (uint8_t *)((IOBufferMemoryDescriptor *)bo->md)->getBytesNoCopy() : nullptr;
}

static void mali_sync_bo(const mali_bo_slot *bo, uint64_t off, uint64_t len, uint32_t op)
{
    if (op != NativeMaliBoSyncInvalidate) yukino_mali_mark_cpu_clean();
    uint8_t *bkva = mali_bo_kva(bo);
    if (bkva) {
        if (op == NativeMaliBoSyncClean)
            yukino_mali_dc_clean(bkva + off, (size_t)len);
        else
            mali_dc_civac(bkva + off, (size_t)len);
        return;
    }
    uint64_t cur = off, end = off + len;
    while (cur < end) {
        IOByteCount seg_len = 0;
        addr64_t pa = bo->md->getPhysicalSegment(cur, &seg_len, 0);
        if (!pa || !seg_len) break;
        uint64_t step = (uint64_t)seg_len;
        if (step > end - cur) step = end - cur;
        void *kva = (void *)phystokv(pa);
        if (op == NativeMaliBoSyncClean)
            yukino_mali_dc_clean(kva, (size_t)step);
        else
            mali_dc_civac(kva, (size_t)step);
        cur += step;
    }
}

class IOAcceleratorES : public IOService {
    OSDeclareDefaultStructors(IOAcceleratorES);
};
OSDefineMetaClassAndStructors(IOAcceleratorES, IOService);

class YukinoMali : public IOAcceleratorES {
    OSDeclareDefaultStructors(YukinoMali);
public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(YukinoMali, IOAcceleratorES);

bool YukinoMali::start(IOService *provider)
{
    if (!IOAcceleratorES::start(provider)) return false;
    setName("YukinoMali");
    setProperty(kIOUserClientClassKey, "YukinoMaliUserClient");
    setProperty("MetalPluginName", "YukinoMaliMetal");
    setProperty("MetalPluginClassName", "YukinoMaliMetalDevice");
    __atomic_store_n(&g_mali_service_reg, 1U, __ATOMIC_RELEASE);
    registerService();
    return true;
}

class YukinoMaliUserClient : public IOUserClient {
    OSDeclareDefaultStructors(YukinoMaliUserClient);
    task_t fOwningTask;
    IOLock *fLock;
    int fAsId;
    uint32_t fInFlightSubmits;
    bool fClosing;
    uint64_t fFenceSeq;
    uint64_t fFaults;
    IOBufferMemoryDescriptor *fPtRoot;
    uint64_t *fL0, *fL1, *fL2_0, *fL2_1;
    mali_bo_slot *fBos;
    IOBufferMemoryDescriptor **fL3Desc;

    uint64_t *getL3Locked(uint32_t l2_idx, bool alloc, bool *l2_dirty);
    bool mapBoLocked(mali_bo_slot *bo, uint64_t iova, uint32_t perms);
    void unmapBoLocked(mali_bo_slot *bo);
    void releaseBoLocked(mali_bo_slot *bo);
    void cleanupAll(void);
    int findFreeSlotLocked(void);
    mali_bo_slot *lookupBoLocked(uint64_t handle);
public:
    bool initWithTask(task_t owningTask, void *securityToken, UInt32 type) APPLE_KEXT_OVERRIDE;
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
    void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *dispatch, OSObject *target, void *reference) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(YukinoMaliUserClient, IOUserClient);

bool YukinoMaliUserClient::initWithTask(task_t owningTask, void *securityToken, UInt32 type)
{
    if (!IOUserClient::initWithTask(owningTask, securityToken, type)) return false;
    fOwningTask = owningTask;
    fLock = nullptr; fAsId = -1; fInFlightSubmits = 0; fClosing = false; fFenceSeq = 0; fFaults = 0;
    fPtRoot = nullptr; fL0 = fL1 = fL2_0 = fL2_1 = nullptr;
    fBos = nullptr; fL3Desc = nullptr;
    return true;
}

bool YukinoMaliUserClient::start(IOService *provider)
{
    if (!IOUserClient::start(provider)) return false;
    fLock = IOLockAlloc();
    if (!fLock) return false;
    fAsId = yukino_mali_as_alloc();
    if (fAsId < 1 || fAsId > 7) { cleanupAll(); return false; }
    fBos = s_uc_bos[fAsId - 1];
    fL3Desc = s_uc_l3_desc[fAsId - 1];
    bzero(fBos, sizeof(mali_bo_slot) * MALI_UC_MAX_BO);
    bzero(fL3Desc, sizeof(IOBufferMemoryDescriptor *) * MALI_UC_L3_GROUPS);

    /* 16 KiB contiguous = 4x 4 KiB pages: L0, L1, L2_0 (0..1G), L2_1 (1..2G) */
    fPtRoot = IOBufferMemoryDescriptor::withOptions(
        kIODirectionInOut | kIOMemoryPhysicallyContiguous, 16384U, 4096U);
    if (!fPtRoot) { cleanupAll(); return false; }
    uint8_t *base = (uint8_t *)fPtRoot->getBytesNoCopy();
    bzero(base, 16384U);
    fL0   = (uint64_t *)(base + 0U);
    fL1   = (uint64_t *)(base + 4096U);
    fL2_0 = (uint64_t *)(base + 8192U);
    fL2_1 = (uint64_t *)(base + 12288U);
    uint64_t p0 = kvtophys((unsigned long)fL0);
    uint64_t p1 = kvtophys((unsigned long)fL1);
    uint64_t p2_0 = kvtophys((unsigned long)fL2_0);
    uint64_t p2_1 = kvtophys((unsigned long)fL2_1);
    if (!p0 || !p1 || !p2_0 || !p2_1) { cleanupAll(); return false; }
    fL0[0] = p1 | MALI_PTE_TBL;
    fL1[0] = p2_0 | MALI_PTE_TBL;
    fL1[1] = p2_1 | MALI_PTE_TBL;
    yukino_mali_dc_clean(base, 16384U);
    if (yukino_mali_as_setup((uint32_t)fAsId, p0) != 0) { cleanupAll(); return false; }
    return true;
}

uint64_t *YukinoMaliUserClient::getL3Locked(uint32_t l2_idx, bool alloc, bool *l2_dirty)
{
    if (l2_idx >= 1024U) return nullptr;
    uint32_t grp = l2_idx >> 2;
    uint32_t sub = l2_idx & 3U;
    if (!fL3Desc[grp]) {
        if (!alloc) return nullptr;
        IOBufferMemoryDescriptor *md = IOBufferMemoryDescriptor::withOptions(
            kIODirectionInOut | kIOMemoryPhysicallyContiguous, 16384U, 4096U);
        if (!md) return nullptr;
        uint8_t *b = (uint8_t *)md->getBytesNoCopy();
        bzero(b, 16384U);
        yukino_mali_dc_clean(b, 16384U);
        fL3Desc[grp] = md;
        for (uint32_t s = 0; s < 4U; ++s) {
            uint32_t idx = (grp << 2) + s;
            uint64_t pa = kvtophys((unsigned long)(b + s * 4096U));
            uint64_t *l2 = (idx < 512U) ? fL2_0 : fL2_1;
            l2[idx & 511U] = pa | MALI_PTE_TBL;
        }
        if (l2_dirty) *l2_dirty = true;
    }
    return (uint64_t *)((uint8_t *)fL3Desc[grp]->getBytesNoCopy() + sub * 4096U);
}

bool YukinoMaliUserClient::mapBoLocked(mali_bo_slot *bo, uint64_t iova, uint32_t perms)
{
    if (bo->mapped || !bo->md || !bo->bytes) return false;
    if (iova < MALI_UC_VA_START || (iova & 0xFFFULL) || bo->bytes > MALI_UC_VA_LIMIT - iova)
        return false;
    uint64_t npages = bo->bytes >> 12;

    /* Pass 1: reject any overlap with existing mappings */
    for (uint64_t p = 0; p < npages; ++p) {
        uint64_t va = iova + (p << 12);
        uint64_t *l3 = getL3Locked((uint32_t)(va >> 21), false, nullptr);
        if (l3 && l3[(va >> 12) & 511U] != 0ULL) return false;
    }

    /* Pass 2: walk physical segments (handles both IOBufferMemoryDescriptor & BoImportHost) */
    uint64_t ap = (perms & NativeMaliBoWrite) ? (1ULL << 6) : (3ULL << 6); /* EL0/GPU RW vs RO */
    uint64_t ate = (1ULL << 2) | ap | (3ULL << 8) | (1ULL << 10) | 3ULL;                 /* Write-Alloc, Exec OK */
    bool l2_dirty = false;
    uint64_t cur_off = 0, mapped_pages = 0;
    uint32_t last_l2 = 0xFFFFFFFFU;
    uint64_t *last_l3 = nullptr;

    uint8_t *kva = mali_bo_kva(bo);
    while (cur_off < bo->bytes) {
        addr64_t pa;
        uint64_t chunk;
        if (kva) {
            uintptr_t va_cur = (uintptr_t)(kva + cur_off);
            pa = kvtophys((unsigned long)va_cur);
            chunk = 16384ULL - (va_cur & 0x3FFFULL);
        } else {
            IOByteCount seg_len = 0;
            pa = bo->md->getPhysicalSegment(cur_off, &seg_len, 0);
            chunk = (uint64_t)seg_len;
        }
        if (!pa || !chunk || (pa & 0xFFFULL)) goto rollback;
        if (chunk > bo->bytes - cur_off) chunk = bo->bytes - cur_off;
        for (uint64_t sub = 0; sub < chunk; sub += 4096ULL) {
            uint64_t va = iova + cur_off + sub;
            uint32_t l2_idx = (uint32_t)(va >> 21);
            uint32_t l3_idx = (uint32_t)((va >> 12) & 511U);
            uint64_t *l3 = getL3Locked(l2_idx, true, &l2_dirty);
            if (!l3) goto rollback;
            if (last_l3 && l2_idx != last_l2)
                yukino_mali_dc_clean(last_l3, 4096U);
            l3[l3_idx] = (pa + sub) | ate;
            last_l2 = l2_idx;
            last_l3 = l3;
            mapped_pages++;
        }
        cur_off += chunk;
    }
    if (last_l3) yukino_mali_dc_clean(last_l3, 4096U);
    if (l2_dirty) yukino_mali_dc_clean(fL2_0, 8192U);
    yukino_mali_as_flush((uint32_t)fAsId);
    bo->gpu_va = iova;
    bo->perms = perms;
    bo->mapped = 1;
    return true;

rollback:
    for (uint64_t p = 0; p < mapped_pages; ++p) {
        uint64_t va = iova + (p << 12);
        uint64_t *l3 = getL3Locked((uint32_t)(va >> 21), false, nullptr);
        if (l3) l3[(va >> 12) & 511U] = 0ULL;
    }
    if (l2_dirty) yukino_mali_dc_clean(fL2_0, 8192U);
    yukino_mali_as_flush((uint32_t)fAsId);
    return false;
}

void YukinoMaliUserClient::unmapBoLocked(mali_bo_slot *bo)
{
    if (!bo || !bo->mapped || !bo->bytes) return;
    uint64_t npages = bo->bytes >> 12;
    uint32_t last_l2 = 0xFFFFFFFFU;
    uint64_t *last_l3 = nullptr;
    for (uint64_t p = 0; p < npages; ++p) {
        uint64_t va = bo->gpu_va + (p << 12);
        uint32_t l2_idx = (uint32_t)(va >> 21);
        uint64_t *l3 = getL3Locked(l2_idx, false, nullptr);
        if (!l3) continue;
        if (last_l3 && l2_idx != last_l2) yukino_mali_dc_clean(last_l3, 4096U);
        l3[(va >> 12) & 511U] = 0ULL;
        last_l2 = l2_idx;
        last_l3 = l3;
    }
    if (last_l3) yukino_mali_dc_clean(last_l3, 4096U);
    yukino_mali_as_flush((uint32_t)fAsId);
    bo->mapped = 0;
    bo->gpu_va = 0;
}

void YukinoMaliUserClient::releaseBoLocked(mali_bo_slot *bo)
{
    if (!bo || !bo->in_use) return;
    if (bo->mapped) unmapBoLocked(bo);
    if (bo->md) {
        bo->md->complete(kIODirectionInOut);
        bo->md->release();
    }
    bzero(bo, sizeof(*bo));
}

void YukinoMaliUserClient::cleanupAll(void)
{
    if (fLock) {
        IOLockLock(fLock);
        fClosing = true;
        for (uint32_t w = 0; fInFlightSubmits > 0U && w < 200U; ++w) {
            IOLockUnlock(fLock);
            IOSleep(1);
            IOLockLock(fLock);
        }
    }
    if (fBos) {
        for (uint32_t i = 0; i < MALI_UC_MAX_BO; ++i)
            if (fBos[i].in_use) releaseBoLocked(&fBos[i]);
        fBos = nullptr;
    }
    if (fAsId >= 1) { yukino_mali_as_free((uint32_t)fAsId); fAsId = -1; }
    if (fL3Desc) {
        for (uint32_t g = 0; g < MALI_UC_L3_GROUPS; ++g)
            if (fL3Desc[g]) { fL3Desc[g]->release(); fL3Desc[g] = nullptr; }
        fL3Desc = nullptr;
    }
    if (fPtRoot) { fPtRoot->release(); fPtRoot = nullptr; }
    fL0 = fL1 = fL2_0 = fL2_1 = nullptr;
    if (fLock) { IOLock *lk = fLock; fLock = nullptr; IOLockUnlock(lk); IOLockFree(lk); }
}

IOReturn YukinoMaliUserClient::clientClose(void) { cleanupAll(); terminate(); return kIOReturnSuccess; }
void YukinoMaliUserClient::stop(IOService *provider) { cleanupAll(); IOUserClient::stop(provider); }

int YukinoMaliUserClient::findFreeSlotLocked(void)
{
    for (uint32_t i = 0; i < MALI_UC_MAX_BO; ++i)
        if (!fBos[i].in_use) return (int)i;
    return -1;
}

mali_bo_slot *YukinoMaliUserClient::lookupBoLocked(uint64_t handle)
{
    if (handle == 0ULL || handle > MALI_UC_MAX_BO) return nullptr;
    mali_bo_slot *bo = &fBos[handle - 1ULL];
    return bo->in_use ? bo : nullptr;
}

IOReturn YukinoMaliUserClient::clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory)
{
    if (!fLock || !fBos || !memory) return kIOReturnBadArgument;
    IOLockLock(fLock);
    mali_bo_slot *bo = lookupBoLocked((uint64_t)type);
    if (!bo || !bo->cpu_mapped || bo->is_host_import || !bo->md) {
        IOLockUnlock(fLock);
        return kIOReturnBadArgument;
    }
    bo->md->retain();
    *memory = bo->md;
    if (options) *options = kIOMapAnywhere | kIOMapWriteCombineCache;
    IOLockUnlock(fLock);
    return kIOReturnSuccess;
}

IOReturn YukinoMaliUserClient::externalMethod(
    uint32_t selector, IOExternalMethodArguments *args,
    IOExternalMethodDispatch *dispatch, OSObject *target, void *reference)
{
    (void)dispatch; (void)target; (void)reference;
    if (!args || !fLock || !fBos || fAsId < 1) return kIOReturnNotReady;
    const void *inBuf = args->structureInput;
    uint32_t inSz = args->structureInputSize;
    void *outBuf = args->structureOutput;
    uint32_t outSz = args->structureOutputSize;

    IOLockLock(fLock);
    if (fClosing || fAsId < 1 || !fBos) { IOLockUnlock(fLock); return kIOReturnNotReady; }
    IOReturn ret = kIOReturnSuccess;

    switch (selector) {
    case NativeMaliMethodQuery: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiQuery) ||
            !outBuf || outSz != sizeof(NativeMaliAbiQuery)) { ret = kIOReturnBadArgument; break; }
        const NativeMaliAbiQuery *in = (const NativeMaliAbiQuery *)inBuf;
        if ((in->abi_version != NativeMaliAbiVersion && in->abi_version != NativeMaliAbiVersionV1) ||
            in->flags != 0U) { ret = kIOReturnBadArgument; break; }
        struct yukino_mali_hw_info hw;
        if (yukino_mali_read_hw_info(&hw) != 0) { ret = kIOReturnNotReady; break; }
        NativeMaliAbiQuery out = {};
        out.abi_version = in->abi_version;
        out.input_bits = (hw.mmu_features & 0xFFU) ? (hw.mmu_features & 0xFFU) : 48U;
        out.output_bits = ((hw.mmu_features >> 8) & 0xFFU) ? ((hw.mmu_features >> 8) & 0xFFU) : 40U;
        out.flags = 0U;
        out.max_bo_bytes = NATIVE_MALI_ABI_MAX_BO_BYTES;
        memcpy(outBuf, &out, sizeof(out));
        args->structureOutputSize = sizeof(out);
        break;
    }
    case NativeMaliMethodGetDeviceInfo: {
        if (inSz != 0U || !outBuf ||
            (outSz != NativeMaliAbiDeviceInfoBytes && outSz != NativeMaliAbiDeviceInfoV1Bytes)) {
            ret = kIOReturnBadArgument; break;
        }
        struct yukino_mali_hw_info hw;
        if (yukino_mali_read_hw_info(&hw) != 0) { ret = kIOReturnNotReady; break; }
        NativeMaliAbiDeviceInfo out = {};
        out.gpu_id             = hw.gpu_id;
        out.shader_present_lo  = (uint32_t)(hw.shader_present & 0xFFFFFFFFULL);
        out.shader_present_hi  = (uint32_t)(hw.shader_present >> 32);
        out.tiler_present_lo   = (uint32_t)(hw.tiler_present & 0xFFFFFFFFULL);
        out.tiler_present_hi   = (uint32_t)(hw.tiler_present >> 32);
        out.thread_max_threads = hw.thread_max_threads;
        out.max_workgroup_size = hw.thread_max_workgroup_size;
        out.max_barrier_size   = hw.thread_max_barrier_size;
        out.l2_features        = hw.l2_features;
        out.core_features      = hw.core_features;
        out.tiler_features     = hw.tiler_features;
        out.flags              = NativeMaliDeviceNonCoherent;
        out.va_start           = MALI_UC_VA_START;
        out.va_size            = MALI_UC_VA_SIZE;
        out.mem_features       = hw.mem_features;
        out.mmu_features       = hw.mmu_features;
        out.afbc_features      = hw.afbc_features;
        for (int i = 0; i < 4; ++i) out.texture_features[i] = hw.texture_features[i];
        uint32_t mtpc = hw.thread_features >> 24;
        uint32_t rpc  = hw.thread_features & 0xFFFFU;
        out.max_tasks_per_core     = mtpc ? mtpc : 1U;
        out.registers_per_core     = rpc ? rpc : (hw.thread_max_threads * 32U);
        out.tls_instances_per_core = hw.thread_tls_alloc ? hw.thread_tls_alloc : hw.thread_max_threads;
        out.pgsize_shift           = NativeMaliAbiPageShift;
        out.vm_op_flags            = NativeMaliAbiVmOpMap | NativeMaliAbiVmOpUnmap;
        memcpy(outBuf, &out, outSz);
        args->structureOutputSize = outSz;
        break;
    }
    case NativeMaliMethodBoAlloc: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiBoAlloc) ||
            !outBuf || outSz != sizeof(NativeMaliAbiBoAllocReply)) { ret = kIOReturnBadArgument; break; }
        const NativeMaliAbiBoAlloc *in = (const NativeMaliAbiBoAlloc *)inBuf;
        if (!in->bytes || (in->bytes & 0xFFFULL) || in->bytes > NATIVE_MALI_ABI_MAX_BO_BYTES) {
            ret = kIOReturnBadArgument; break;
        }
        int slot = findFreeSlotLocked();
        if (slot < 0) { ret = kIOReturnNoMemory; break; }
        uint64_t alloc_sz = (in->bytes + 0x3FFFULL) & ~0x3FFFULL;
        IOBufferMemoryDescriptor *md = IOBufferMemoryDescriptor::withOptions(
            kIODirectionInOut | kIOMemoryKernelUserShared, (vm_size_t)alloc_sz, 4096U);
        if (!md) { ret = kIOReturnNoMemory; break; }
        if (md->prepare(kIODirectionInOut) != kIOReturnSuccess) {
            md->release(); ret = kIOReturnNoMemory; break;
        }
        void *kva = md->getBytesNoCopy();
        if (kva) { bzero(kva, (size_t)alloc_sz); mali_dc_civac(kva, (size_t)alloc_sz); }
        mali_bo_slot *bo = &fBos[slot];
        bzero(bo, sizeof(*bo));
        bo->md = md; bo->bytes = in->bytes; bo->alloc_bytes = alloc_sz; bo->in_use = 1;
        NativeMaliAbiBoAllocReply out = { (uint64_t)(slot + 1U) };
        memcpy(outBuf, &out, sizeof(out));
        args->structureOutputSize = sizeof(out);
        break;
    }
    case NativeMaliMethodBoMap: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiBoMap) ||
            !outBuf || outSz != sizeof(NativeMaliAbiBoMapReply)) { ret = kIOReturnBadArgument; break; }
        const NativeMaliAbiBoMap *in = (const NativeMaliAbiBoMap *)inBuf;
        if (in->reserved != 0U || !(in->permissions & NativeMaliBoRead) ||
            (in->permissions & ~(NativeMaliBoRead | NativeMaliBoWrite))) {
            ret = kIOReturnBadArgument; break;
        }
        mali_bo_slot *bo = lookupBoLocked(in->handle);
        if (!bo || bo->mapped || !mapBoLocked(bo, in->iova, in->permissions)) {
            ret = kIOReturnBadArgument; break;
        }
        NativeMaliAbiBoMapReply out = { in->iova };
        memcpy(outBuf, &out, sizeof(out));
        args->structureOutputSize = sizeof(out);
        break;
    }
    case NativeMaliMethodBoFree: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiBoFree) || outSz != 0U) { ret = kIOReturnBadArgument; break; }
        mali_bo_slot *bo = lookupBoLocked(((const NativeMaliAbiBoFree *)inBuf)->handle);
        if (!bo) { ret = kIOReturnBadArgument; break; }
        releaseBoLocked(bo);
        break;
    }
    case NativeMaliMethodBoCpuMap: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiBoCpuMap) ||
            !outBuf || outSz != sizeof(NativeMaliAbiBoCpuMapReply)) { ret = kIOReturnBadArgument; break; }
        const NativeMaliAbiBoCpuMap *in = (const NativeMaliAbiBoCpuMap *)inBuf;
        mali_bo_slot *bo = lookupBoLocked(in->handle);
        if (!bo || bo->is_host_import) { ret = kIOReturnBadArgument; break; }
        bo->cpu_mapped = 1;
        NativeMaliAbiBoCpuMapReply out = { (uint32_t)in->handle, 0U, bo->alloc_bytes };
        memcpy(outBuf, &out, sizeof(out));
        args->structureOutputSize = sizeof(out);
        break;
    }
    case NativeMaliMethodBoCpuUnmap: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiBoCpuUnmap) || outSz != 0U) { ret = kIOReturnBadArgument; break; }
        const NativeMaliAbiBoCpuUnmap *in = (const NativeMaliAbiBoCpuUnmap *)inBuf;
        if (in->reserved != 0U || in->token != (uint32_t)in->handle) { ret = kIOReturnBadArgument; break; }
        mali_bo_slot *bo = lookupBoLocked(in->handle);
        if (!bo || !bo->cpu_mapped) { ret = kIOReturnBadArgument; break; }
        mali_sync_bo(bo, 0ULL, bo->bytes, NativeMaliBoSyncClean);
        bo->cpu_mapped = 0;
        break;
    }
    case NativeMaliMethodSubmit: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiSubmit) ||
            !outBuf || outSz != sizeof(NativeMaliAbiSubmitReply)) { ret = kIOReturnBadArgument; break; }
        const NativeMaliAbiSubmit *in = (const NativeMaliAbiSubmit *)inBuf;
        if (!in->job_chain || (in->job_chain & 63ULL) || in->flags != 0U || in->reserved != 0U) {
            ret = kIOReturnBadArgument; break;
        }
        mali_bo_slot *jc_bo = nullptr;
        for (uint32_t i = 0; i < MALI_UC_MAX_BO; ++i) {
            if (fBos[i].in_use && fBos[i].mapped &&
                in->job_chain >= fBos[i].gpu_va &&
                in->job_chain + 64ULL <= fBos[i].gpu_va + fBos[i].bytes) {
                jc_bo = &fBos[i]; break;
            }
        }
        if (!jc_bo) { ret = kIOReturnBadArgument; break; }
        uint64_t jc_off = in->job_chain - jc_bo->gpu_va;
        uint32_t word4 = 0;
        uint8_t *jkva = mali_bo_kva(jc_bo);
        if (jkva) {
            memcpy(&word4, jkva + jc_off + 16ULL, 4U);
        } else {
            uint64_t hdr_line = (jc_off + 16ULL) & ~63ULL;
            uint64_t sync_len = (jc_bo->bytes - hdr_line >= 64ULL) ? 64ULL : (jc_bo->bytes - hdr_line);
            mali_sync_bo(jc_bo, hdr_line, sync_len, NativeMaliBoSyncCleanInvalidate);
            if (jc_bo->md->readBytes(jc_off + 16ULL, &word4, 4U) != 4U) {
                ret = kIOReturnIOError; break;
            }
        }
        uint32_t job_type = (word4 >> 1) & 0x7FU;
        uint32_t js_slot = (job_type == 9U) ? 0U : 1U;
        uint32_t as_id = (uint32_t)fAsId;
        uint64_t jc_va = in->job_chain, wfence = in->wait_fence, ofence = 0;
        struct yukino_mali_fault fl = {};
        fInFlightSubmits++;
        IOLockUnlock(fLock);
        int rc = yukino_mali_submit(as_id, js_slot, jc_va, wfence, 500000U, &ofence, &fl);
        IOLockLock(fLock);
        fInFlightSubmits--;
        if (fClosing || fAsId < 1) { ret = kIOReturnNotReady; break; }
        if (rc != 0) {
            fFaults++;
            IOLog("YukinoMali: submit fault as=%d js=%u jt=%u jc=0x%llx rc=%d jst=0x%x mmu=0x%x fa=0x%llx\n",
                  fAsId, js_slot, job_type, (unsigned long long)jc_va, rc, fl.jst, fl.mf, (unsigned long long)fl.fa);
            ret = kIOReturnIOError;
            break;
        }
        fFenceSeq = ofence;
        NativeMaliAbiSubmitReply out = { ofence };
        memcpy(outBuf, &out, sizeof(out));
        args->structureOutputSize = sizeof(out);
        break;
    }
    case NativeMaliMethodWaitFence: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiWaitFence) || outSz != 0U) { ret = kIOReturnBadArgument; break; }
        const NativeMaliAbiWaitFence *in = (const NativeMaliAbiWaitFence *)inBuf;
        if (in->fence == 0ULL || in->fence > fFenceSeq) { ret = kIOReturnBadArgument; break; }
        uint32_t as_id = (uint32_t)fAsId;
        uint64_t wfence = in->fence;
        fInFlightSubmits++;
        IOLockUnlock(fLock);
        int rc = yukino_mali_wait_fence(as_id, wfence, 500000U, nullptr);
        IOLockLock(fLock);
        fInFlightSubmits--;
        if (rc != 0) { fFaults++; ret = kIOReturnIOError; }
        break;
    }
    case NativeMaliMethodGetStatus: {
        if (inSz != 0U || !outBuf || outSz != sizeof(NativeMaliAbiStatus)) { ret = kIOReturnBadArgument; break; }
        NativeMaliAbiStatus out = { fFaults, __atomic_load_n(&g_mali_resets, __ATOMIC_ACQUIRE) };
        memcpy(outBuf, &out, sizeof(out));
        args->structureOutputSize = sizeof(out);
        break;
    }
    case NativeMaliMethodReset: {
        if (inSz != 0U || outSz != 0U) { ret = kIOReturnBadArgument; break; }
        __atomic_fetch_add(&g_mali_resets, 1ULL, __ATOMIC_RELEASE);
        yukino_mali_as_flush((uint32_t)fAsId);
        break;
    }
    case NativeMaliMethodBoImportHost: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiBoImportHost) ||
            !outBuf || outSz != sizeof(NativeMaliAbiBoImportHostReply)) { ret = kIOReturnBadArgument; break; }
        const NativeMaliAbiBoImportHost *in = (const NativeMaliAbiBoImportHost *)inBuf;
        if (!in->address || (in->address & 0xFFFULL) || !in->bytes || (in->bytes & 0xFFFULL) ||
            in->bytes > NATIVE_MALI_ABI_MAX_BO_BYTES || in->flags != 0U || in->reserved != 0U || !fOwningTask) {
            ret = kIOReturnBadArgument; break;
        }
        int slot = findFreeSlotLocked();
        if (slot < 0) { ret = kIOReturnNoMemory; break; }
        IOMemoryDescriptor *md = IOMemoryDescriptor::withAddressRange(
            (mach_vm_address_t)in->address, (mach_vm_size_t)in->bytes, kIODirectionInOut, fOwningTask);
        if (!md) { ret = kIOReturnNoMemory; break; }
        if (md->prepare(kIODirectionInOut) != kIOReturnSuccess) {
            md->release(); ret = kIOReturnNotReadable; break;
        }
        mali_bo_slot *bo = &fBos[slot];
        bzero(bo, sizeof(*bo));
        bo->md = md; bo->bytes = in->bytes; bo->alloc_bytes = in->bytes;
        bo->in_use = 1; bo->is_host_import = 1;
        NativeMaliAbiBoImportHostReply out = { (uint64_t)(slot + 1U) };
        memcpy(outBuf, &out, sizeof(out));
        args->structureOutputSize = sizeof(out);
        break;
    }
    case NativeMaliMethodBoSync: {
        if (!inBuf || inSz != sizeof(NativeMaliAbiBoSync) || outSz != 0U) { ret = kIOReturnBadArgument; break; }
        const NativeMaliAbiBoSync *in = (const NativeMaliAbiBoSync *)inBuf;
        if (in->reserved != 0U || !in->bytes ||
            (in->op != NativeMaliBoSyncClean && in->op != NativeMaliBoSyncInvalidate &&
             in->op != NativeMaliBoSyncCleanInvalidate)) { ret = kIOReturnBadArgument; break; }
        mali_bo_slot *bo = lookupBoLocked(in->handle);
        if (!bo || !bo->md || in->offset > bo->bytes || in->bytes > bo->bytes - in->offset) {
            ret = kIOReturnBadArgument; break;
        }
        mali_sync_bo(bo, in->offset, in->bytes, in->op);
        break;
    }
    default:
        ret = kIOReturnUnsupported;
        break;
    }

    IOLockUnlock(fLock);
    return ret;
}

extern "C" void yukino_mali_uc_diag(char *buf, size_t cap)
{
    if (!buf || !cap) return;
    unsigned reg = __atomic_load_n(&g_mali_service_reg, __ATOMIC_ACQUIRE);
    struct yukino_mali_hw_info hw;
    int ok = (!chopin_is_qemu && reg && yukino_mali_read_hw_info(&hw) == 0) ? 1 : 0;
    snprintf(buf, cap, "ok=%d reg=%u abi=2 gpu=0x%x sh=0x%llx",
             ok, reg, ok ? hw.gpu_id : 0U, ok ? (unsigned long long)hw.shader_present : 0ULL);
}

#pragma clang attribute pop
#endif /* YUKINO_EXPERIMENTAL_CLANG */
