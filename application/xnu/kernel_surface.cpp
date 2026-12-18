/*
MIT License

Copyright (c) 2026 dipa-studio

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

 * Adapted from ios-sweet 45263bee51df (IOSurface/display ABI).
 */
/*
 * Built-in IOSurface for YUKINO.
 *
 * Apple's IOSurface kext is closed. IOSurface.framework (iOS 16.7) finds
 * IOServiceNameMatching("IOCoreSurfaceRoot"), opens it with type 0 and
 * talks to the user client below:
 *
 *   sel 13  limits: struct out 0x18, u16 at +0x16 must be 1 (ABI version),
 *           +0 offset alignment mask, +4 bytes-per-row alignment mask
 *   sel 0   create: scalar [parent id], struct in = serialized property
 *           dictionary (binary or XML), struct out = lock result (0xa68)
 *   sel 4   lookup by id: scalar [id], struct out = lock result
 *   sel 34  lookup by mach port: scalar [port name], struct out = lock result
 *   sel 35  create mach port: scalars [id, options], scalar out [port name]
 *   traps   0/1 use count +/- (id, category), 2 lock / 3 unlock
 *           (id, options, &seed), 4/5 release (id)
 *
 * The lock result tells the library where the surface lives in the
 * caller's address space: +0 pixels, +8 shared state page (registry id,
 * seed at +0xc), +0x10 timestamps, then id, sizes and geometry (layout in
 * yukino_surface_fill_result). Every surface is wired kernel memory mapped
 * into each task that creates or looks it up; mappings are counted per
 * client and dropped on release or close.
 *
 * Unsupported accelerators/shared events fail explicitly. CPU surfaces only.
 */
#include "lk/xnu_surface.h"
#include <lk/xnu_surface_use.h>

#if defined(YUKINO_EXPERIMENTAL_CLANG)
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <lk/xnu_user_memory.h>
#include <IOKit/system.h>
extern "C" int copyout_atomic32(uint32_t,user_addr_t);
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSUnserialize.h>
#include <libkern/c++/OSSerialize.h>
#include <libkern/c++/OSString.h>
#include <sys/proc.h>
#include <pexpert/pexpert.h>

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

enum {
	kYukinoSurfaceCreate             = 0,
	kYukinoSurfaceLookup             = 4,
	kYukinoSurfaceLimits             = 13,
	kYukinoSurfaceLookupFromPort     = 34,
	kYukinoSurfaceCreatePort         = 35,
};

enum {
	kYukinoSurfaceTrapIncrementUse   = 0,
	kYukinoSurfaceTrapDecrementUse   = 1,
	kYukinoSurfaceTrapLock           = 2,
	kYukinoSurfaceTrapUnlock         = 3,
	kYukinoSurfaceTrapRelease        = 4,
	kYukinoSurfaceTrapReleaseFailed  = 5,
};

#define YUKINO_SURFACE_RESULT_SIZE       0xa68
#define YUKINO_SURFACE_MAX_ID            4096
#define YUKINO_SURFACE_MAX_DIM           16384
#define YUKINO_SURFACE_MAX_ALLOC         (256u << 20)
#define YUKINO_SURFACE_MAX_PROPS         (64u << 10)
#define YUKINO_SURFACE_ROW_ALIGN         64
#define YUKINO_SURFACE_TIMESTAMPS        0x800   /* offset in the state page */
#define YUKINO_SURFACE_STATE_SEED        0xc     /* u32 in the state page */
#define kIOSurfaceLockReadOnly          0x1

static IOLock       *yukino_surface_lock;
static YukinoSurface *yukino_surface_table[YUKINO_SURFACE_MAX_ID];
static uint32_t      yukino_surface_next_id = 1;
static uint32_t      yukino_surface_creates_logged;
static uint64_t      yukino_surface_wired;       /* bytes of buffer surfaces */
#define YUKINO_SURFACE_WIRED_MAX         (1536ull << 20)

static void wk_sid_del(uint32_t id);
OSDefineMetaClassAndStructors(YukinoSurface, OSObject);

void
YukinoSurface::free()
{
    /* Ports and queued frames keep the object alive after its last mapping.
     * Retire the weak id only at final destruction, before freeing storage. */
    if(id && id<YUKINO_SURFACE_MAX_ID && yukino_surface_lock){
        IOLockLock(yukino_surface_lock);
        if(yukino_surface_table[id]==this)yukino_surface_table[id]=NULL;
        IOLockUnlock(yukino_surface_lock);
    }
    wk_sid_del(id);
	if (OSDynamicCast(IOBufferMemoryDescriptor, memory) != NULL) {
		OSAddAtomic64(-(SInt64)allocSize, (volatile SInt64 *)&yukino_surface_wired);
	}
	OSSafeReleaseNULL(kernelMap);
	OSSafeReleaseNULL(memory);
	OSSafeReleaseNULL(state);
	OSSafeReleaseNULL(values);
	OSObject::free();
}

uintptr_t
YukinoSurface::kernelAddress()
{
	IOBufferMemoryDescriptor *buffer = OSDynamicCast(IOBufferMemoryDescriptor, memory);
	if (buffer != NULL) {
		return (uintptr_t)buffer->getBytesNoCopy();
	}
	IOLockLock(yukino_surface_lock);
	if (kernelMap == NULL && memory != NULL) {
		kernelMap = memory->map(kIOMapWriteCombineCache);
	}
	IOLockUnlock(yukino_surface_lock);
	return kernelMap != NULL ? (uintptr_t)kernelMap->getVirtualAddress() : 0;
}

static uint32_t *
yukino_surface_seed(YukinoSurface *s)
{
	return (uint32_t *)((uint8_t *)s->state->getBytesNoCopy() + YUKINO_SURFACE_STATE_SEED);
}

static uint32_t *yukino_surface_use(YukinoSurface *s)
{return (uint32_t *)((uint8_t *)s->state->getBytesNoCopy()+0x18);}

void YukinoSurface::beginDisplayUse()
{if(lk_surface_use_adjust(yukino_surface_use(this),1,1))panic("IOSurface display use overflow");}
void YukinoSurface::endDisplayUse()
{if(lk_surface_use_adjust(yukino_surface_use(this),1,-1))panic("IOSurface display use underflow");}

/*
 * Assign a weak identity slot. Mappings, Mach send rights and pending display
 * frames each hold actual OSObject references. Lock held. Never reuse an id
 * merely because its last client mapping closed while a port is still live.
 */
static bool
yukino_surface_insert_locked(YukinoSurface *s)
{
	for (uint32_t n = 0; n < YUKINO_SURFACE_MAX_ID - 1; n++) {
		uint32_t id = yukino_surface_next_id;
		yukino_surface_next_id = id + 1 < YUKINO_SURFACE_MAX_ID ? id + 1 : 1;
		if (yukino_surface_table[id] == NULL) {
			s->id = id;
			yukino_surface_table[id] = s;
			*(uint64_t *)s->state->getBytesNoCopy() = id;   /* registry id */
			return true;
		}
	}
	return false;
}

YukinoSurface *
yukino_surface_copy(uint32_t id)
{
	YukinoSurface *s = NULL;
	if (id == 0 || id >= YUKINO_SURFACE_MAX_ID || yukino_surface_lock == NULL) {
		return NULL;
	}
	IOLockLock(yukino_surface_lock);
	s = yukino_surface_table[id];
    /* free() retires the weak pointer under this lock. Try-retain refuses an
     * object already marked dying; never resurrect it with retain(). */
    if(s != NULL && !s->taggedTryRetain(NULL))s=NULL;
	IOLockUnlock(yukino_surface_lock);
	return s;
}

/* The table lock; the framebuffer may publish a surface before the root starts. */
static bool
yukino_surface_init_lock(void)
{
	if (yukino_surface_lock == NULL) {
		IOLock *lock = IOLockAlloc();
        if(!lock)return false;
		if (!OSCompareAndSwapPtr(NULL, lock, &yukino_surface_lock)) {
			IOLockFree(lock);
		}
	}
    return true;
}

static YukinoSurface *
yukino_surface_alloc(void)
{
	if(!yukino_surface_init_lock())return NULL;
	YukinoSurface *s = OSTypeAlloc(YukinoSurface);
	if (s == NULL || !s->init()) {
		OSSafeReleaseNULL(s);
		return NULL;
	}
	s->state = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
	    kIODirectionInOut | kIOMemoryKernelUserShared, page_size, page_size);
	if (s->state == NULL) {
		s->release();
		return NULL;
	}
	bzero(s->state->getBytesNoCopy(), page_size);
	s->values=OSDictionary::withCapacity(4);
	if(!s->values){s->release();return NULL;}
	return s;
}

static bool
yukino_surface_publish(YukinoSurface *s)
{
	bool ok;
	IOLockLock(yukino_surface_lock);
	ok = yukino_surface_insert_locked(s);
	IOLockUnlock(yukino_surface_lock);
	return ok;
}

YukinoSurface *
yukino_surface_create_physical(uint64_t phys, uint32_t width, uint32_t height,
    uint32_t bytesPerRow, uint32_t pixelFormat)
{
	if(!phys || width==0 || height==0 || width>YUKINO_SURFACE_MAX_DIM || height>YUKINO_SURFACE_MAX_DIM ||
	   bytesPerRow<(uint64_t)width*4 || (uint64_t)bytesPerRow*height>YUKINO_SURFACE_MAX_ALLOC ||
	   phys>~0ULL-round_page((uint64_t)bytesPerRow*height))return NULL;
	YukinoSurface *s = yukino_surface_alloc();
	if (s == NULL) {
		return NULL;
	}
	s->width = width;
	s->height = height;
	s->bytesPerRow = bytesPerRow;
	s->bytesPerElement = 4;
	s->elementWidth = s->elementHeight = 1;
	s->pixelFormat = pixelFormat;
	s->allocSize = (uint32_t)round_page(bytesPerRow * height);
	s->memory = IOMemoryDescriptor::withPhysicalAddress(phys, s->allocSize, kIODirectionInOut);
	s->mapCache = kIOMapWriteCombineCache;
	if (s->memory == NULL || !yukino_surface_publish(s)) {
		s->release();
		return NULL;
	}
	return s;
}

/* Shared allocator for client surfaces and the cached default framebuffer.
 * The latter must never alias the physical scanout or its power-off fade. */
static IOReturn yukino_surface_storage(YukinoSurface *s)
{
    IOBufferMemoryDescriptor *mem=NULL;
    if((uint64_t)OSAddAtomic64(s->allocSize,(volatile SInt64 *)&yukino_surface_wired)+
       s->allocSize<=YUKINO_SURFACE_WIRED_MAX)
        mem=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
            kIODirectionInOut|kIOMemoryKernelUserShared,s->allocSize,page_size);
    if(!mem){
        OSAddAtomic64(-(SInt64)s->allocSize,(volatile SInt64 *)&yukino_surface_wired);
        return kIOReturnNoMemory;
    }
    bzero(mem->getBytesNoCopy(),s->allocSize);
    s->memory=mem;s->mapCache=kIOMapDefaultCache;
    return yukino_surface_publish(s) ? kIOReturnSuccess:kIOReturnNoResources;
}

YukinoSurface *yukino_surface_create_buffer(uint32_t width,uint32_t height,
    uint32_t bytesPerRow,uint32_t pixelFormat)
{
    if(!width || !height || width>YUKINO_SURFACE_MAX_DIM || height>YUKINO_SURFACE_MAX_DIM ||
       bytesPerRow<(uint64_t)width*4 || (uint64_t)bytesPerRow*height>YUKINO_SURFACE_MAX_ALLOC)return NULL;
    YukinoSurface *s=yukino_surface_alloc();
    if(!s)return NULL;
    s->width=width;s->height=height;s->bytesPerRow=bytesPerRow;s->pixelFormat=pixelFormat;
    s->bytesPerElement=4;s->elementWidth=s->elementHeight=1;
    s->allocSize=(uint32_t)round_page((uint64_t)bytesPerRow*height);
    if(yukino_surface_storage(s)!=kIOReturnSuccess){s->release();return NULL;}
    return s;
}

mach_port_name_t
yukino_surface_port_in_task(YukinoSurface *s, task_t task)
{
	mach_port_name_t name = 0;
	IOUserClient::copyPortNameForObjectInTask(task, s, &name);
	return name;
}

static uint32_t
yukino_dict_u32(OSDictionary *dict, const char *key, uint32_t def)
{
	OSNumber *n = OSDynamicCast(OSNumber, dict->getObject(key));
	return n != NULL ? (n->unsigned64BitValue()>0xffffffffULL ? 0xffffffffU:n->unsigned32BitValue()) : def;
}

static uint32_t
yukino_div_up(uint32_t a, uint32_t b)
{
	return b > 1 ? (a + b - 1) / b : a;
}

static uint32_t
yukino_row_bytes(uint32_t width, uint32_t ew, uint32_t bpe)
{
	uint64_t row = (uint64_t)yukino_div_up(width, ew) * bpe;
	return (uint32_t)((row + YUKINO_SURFACE_ROW_ALIGN - 1) & ~(uint64_t)(YUKINO_SURFACE_ROW_ALIGN - 1));
}

/* Geometry from the creation properties (IOSurface.h keys). */
static IOReturn
yukino_surface_layout(YukinoSurface *s, OSDictionary *props)
{
	uint64_t end;

	s->width = yukino_dict_u32(props, "IOSurfaceWidth", 0);
	s->height = yukino_dict_u32(props, "IOSurfaceHeight", 0);
	uint32_t bpe=yukino_dict_u32(props,"IOSurfaceBytesPerElement",4);
	uint32_t ew=yukino_dict_u32(props,"IOSurfaceElementWidth",1);
	uint32_t eh=yukino_dict_u32(props,"IOSurfaceElementHeight",1);
	if(!bpe || bpe>64 || !ew || ew>255 || !eh || eh>255)return kIOReturnBadArgument;
	s->bytesPerElement=(uint16_t)bpe;s->elementWidth=(uint8_t)ew;s->elementHeight=(uint8_t)eh;
	s->pixelFormat = yukino_dict_u32(props, "IOSurfacePixelFormat", 0);
	s->cacheMode = yukino_dict_u32(props, "IOSurfaceCacheMode", 0);
	s->offset = yukino_dict_u32(props, "IOSurfaceOffset", 0);
	if (s->width > YUKINO_SURFACE_MAX_DIM || s->height > YUKINO_SURFACE_MAX_DIM ||
	    s->bytesPerElement > 64 || s->elementWidth == 0 || s->elementHeight == 0) {
		return kIOReturnBadArgument;
	}
	s->bytesPerRow = yukino_dict_u32(props, "IOSurfaceBytesPerRow",
	    yukino_row_bytes(s->width, s->elementWidth, s->bytesPerElement));
	if (s->bytesPerRow < (uint64_t)yukino_div_up(s->width, s->elementWidth) * s->bytesPerElement) {
		return kIOReturnBadArgument;
	}
	end = (uint64_t)s->offset + (uint64_t)s->bytesPerRow * yukino_div_up(s->height, s->elementHeight);

	OSArray *planes = OSDynamicCast(OSArray, props->getObject("IOSurfacePlaneInfo"));
	s->planeCount = 0;
	if (planes != NULL) {
		uint64_t next = s->offset;
		if (planes->getCount() > YUKINO_SURFACE_MAX_PLANES) {
			return kIOReturnBadArgument;
		}
		for (unsigned int i = 0; i < planes->getCount(); i++) {
			OSDictionary *pd = OSDynamicCast(OSDictionary, planes->getObject(i));
			struct yukino_surface_plane *p = &s->planes[i];
			if (pd == NULL) {
				return kIOReturnBadArgument;
			}
			p->width = yukino_dict_u32(pd, "IOSurfacePlaneWidth", s->width);
			p->height = yukino_dict_u32(pd, "IOSurfacePlaneHeight", s->height);
			bpe=yukino_dict_u32(pd,"IOSurfacePlaneBytesPerElement",1);
			ew=yukino_dict_u32(pd,"IOSurfacePlaneElementWidth",1);
			eh=yukino_dict_u32(pd,"IOSurfacePlaneElementHeight",1);
			if(!bpe || bpe>64 || !ew || ew>255 || !eh || eh>255)return kIOReturnBadArgument;
			p->bytesPerElement=(uint16_t)bpe;p->elementWidth=(uint8_t)ew;p->elementHeight=(uint8_t)eh;
			if (p->width > YUKINO_SURFACE_MAX_DIM || p->height > YUKINO_SURFACE_MAX_DIM ||
			    p->bytesPerElement > 64 || p->elementWidth == 0 || p->elementHeight == 0) {
				return kIOReturnBadArgument;
			}
			p->bytesPerRow = yukino_dict_u32(pd, "IOSurfacePlaneBytesPerRow",
			    yukino_row_bytes(p->width, p->elementWidth, p->bytesPerElement));
			uint64_t min_bpr = (uint64_t)yukino_div_up(p->width, p->elementWidth) * p->bytesPerElement;
				uint64_t needed = (uint64_t)p->bytesPerRow * (uint64_t)yukino_div_up(p->height, p->elementHeight);
				if (p->bytesPerRow < min_bpr || needed > YUKINO_SURFACE_MAX_ALLOC || next > YUKINO_SURFACE_MAX_ALLOC)
					return kIOReturnBadArgument;
				p->offset = yukino_dict_u32(pd, "IOSurfacePlaneOffset", (uint32_t)next);
				p->size = yukino_dict_u32(pd, "IOSurfacePlaneSize", (uint32_t)needed);
				uint64_t plane_end = (uint64_t)p->offset + (uint64_t)p->size;
				if (p->size < needed || plane_end < (uint64_t)p->offset || plane_end > YUKINO_SURFACE_MAX_ALLOC)
					return kIOReturnBadArgument;
				next = round_page(plane_end);
				if (plane_end > end) end = plane_end;
			}
			s->planeCount = planes->getCount();
	}

	if (end == 0 || end > YUKINO_SURFACE_MAX_ALLOC) return kIOReturnNoMemory;
		uint64_t alloc = yukino_dict_u32(props, "IOSurfaceAllocSize", 0);
	if (alloc < end) {
		alloc = end;
	}
	alloc = round_page(alloc);
	if (alloc == 0 || alloc > YUKINO_SURFACE_MAX_ALLOC) {
		return kIOReturnNoMemory;
	}
	s->allocSize = (uint32_t)alloc;
	return kIOReturnSuccess;
}

/* Per-client mapping of one surface. */
class YukinoSurfaceRef : public OSObject {
	OSDeclareDefaultStructors(YukinoSurfaceRef);

public:
	YukinoSurface *surface;
	IOMemoryMap  *data;
	IOMemoryMap  *state;
	uint32_t      count;
    uint8_t       useCategories;

	bool init() APPLE_KEXT_OVERRIDE { return OSObject::init(); }
	void free() APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(YukinoSurfaceRef, OSObject);

void
YukinoSurfaceRef::free()
{
	OSSafeReleaseNULL(data);
	OSSafeReleaseNULL(state);
	if (surface != NULL) {
		for(unsigned category=0;category<2;++category) {
			if(useCategories&(1U<<category)) {
				(void)lk_surface_use_adjust(yukino_surface_use(surface),category,-1);
			}
		}
		surface->release();
		surface = NULL;
	}
	OSObject::free();
}

class IOCoreSurfaceRoot : public IOService {
	OSDeclareDefaultStructors(IOCoreSurfaceRoot);

public:
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
};

extern "C" int yukino_wifi_is_run(void);
static uint32_t wk_diag_mode = 1;

OSDefineMetaClassAndStructors(IOCoreSurfaceRoot, IOService);

bool
IOCoreSurfaceRoot::start(IOService *provider)
{
	int enabled=0;
	if (!PE_parse_boot_argn("yukino-gui",&enabled,sizeof(enabled)) || enabled!=1 || !IOService::start(provider)) {
		return false;
	}
	if(!yukino_surface_init_lock())return false;
	setProperty(kIOUserClientClassKey, "IOSurfaceRootUserClient");
	registerService();
	uint32_t wd = 1;
	if (PE_parse_boot_argn("yukino-ws-diag", &wd, sizeof(wd)) && wd <= 2) wk_diag_mode = wd;
	else wk_diag_mode = 1;
	IOLog("YN:SF ok wd=%u\n", wk_diag_mode);
	return true;
}

class IOSurfaceRootUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IOSurfaceRootUserClient);

	task_t   fTask;
	IOLock  *fLock;
	OSArray *fRefs;

	YukinoSurfaceRef *findRef(uint32_t id, unsigned int *index);
	IOReturn addRef(YukinoSurface *s, YukinoSurfaceRef **refOut, bool *existing);
	IOReturn returnSurface(YukinoSurface *s, IOExternalMethodArguments *args);
	IOReturn create(IOExternalMethodArguments *args);

public:
	bool initWithTask(task_t owningTask, void *securityID, UInt32 type) APPLE_KEXT_OVERRIDE;
	void free() APPLE_KEXT_OVERRIDE;
	IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
	    IOExternalMethodDispatch *dispatch, OSObject *target,
	    void *reference) APPLE_KEXT_OVERRIDE;
	IOExternalTrap *getTargetAndTrapForIndex(IOService **targetP, UInt32 index) APPLE_KEXT_OVERRIDE;

    IOReturn trapIncrementUse(void *id, void *category, void *, void *, void *, void *);
    IOReturn trapDecrementUse(void *id, void *category, void *, void *, void *, void *);
    IOReturn changeUse(uint32_t id,unsigned category,bool increment);
	IOReturn attachments(uint32_t selector,IOExternalMethodArguments *args);
	IOReturn trapLock(void *id, void *options, void *seedOut, void *, void *, void *);
	IOReturn trapUnlock(void *id, void *options, void *seedOut, void *, void *, void *);
	IOReturn trapRelease(void *id, void *, void *, void *, void *, void *);
};

OSDefineMetaClassAndStructors(IOSurfaceRootUserClient, IOUserClient);


#define WK_SID_SLOTS 32
static uint32_t wk_sids[WK_SID_SLOTS];
static uint32_t wk_log_cnt;
static uint32_t wk_b3a8_desc_cnt;

static inline bool wk_diag_enabled(void)
{
    uint32_t m = wk_diag_mode;
    if (m == 0) return false;
    if (m == 2) return true;
    return yukino_wifi_is_run() != 0;
}
static bool wk_sid_has(uint32_t id)
{
    if (!id) return false;
    for (uint32_t i = 0; i < WK_SID_SLOTS; ++i) {
        if (__atomic_load_n(&wk_sids[i], __ATOMIC_ACQUIRE) == id) return true;
    }
    return false;
}
static void wk_sid_add(uint32_t id)
{
    if (!id || wk_sid_has(id)) return;
    for (uint32_t i = 0; i < WK_SID_SLOTS; ++i) {
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&wk_sids[i], &expected, id, false,
                __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            return;
        }
    }
}
static void wk_sid_del(uint32_t id)
{
    if (!id) return;
    for (uint32_t i = 0; i < WK_SID_SLOTS; ++i) {
        uint32_t expected = id;
        if (__atomic_compare_exchange_n(&wk_sids[i], &expected, 0, false,
                __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            return;
        }
    }
}
static uint32_t wk_px_rgb(uint32_t fmt, uint32_t px)
{
    if (fmt == 0x77333072U || fmt == 0x62336138U) {
        uint32_t r = ((px >> 22) & 0x3ffU) >> 2;
        uint32_t g = ((px >> 12) & 0x3ffU) >> 2;
        uint32_t b = ((px >> 2) & 0x3ffU) >> 2;
        return (r << 16) | (g << 8) | b;
    }
    return px & 0x00ffffffU;
}
struct wk_digest_res {
    bool valid;
    bool has_alpha;
    const char *tag;
    uint32_t rgb[3];
    uint32_t h;
    uint32_t u;
    uint32_t nz;
    uint8_t a[3];
    uint32_t anz;
};
static bool wk_plane_in_bounds(uint32_t allocSize, uint32_t off, uint32_t bpr,
    uint32_t w, uint32_t h, uint32_t bpe)
{
    if (w < 4 || h < 4 || bpe == 0) return false;
    uint64_t row_bytes = (uint64_t)w * bpe;
    if (bpr < row_bytes) return false;
    if (off >= allocSize) return false;
    uint64_t span = (uint64_t)(h - 1) * bpr + row_bytes;
    return span <= (uint64_t)(allocSize - off);
}
static void wk_surf_digest(YukinoSurface *s, struct wk_digest_res *r)
{
    bzero(r, sizeof(*r));
    r->tag = "unk";
    uintptr_t va = s->kernelAddress();
    if (!va) return;

    uint32_t fmt = s->pixelFormat;
    uint32_t p0_off = 0, p0_bpr = 0, p0_w = 0, p0_h = 0, p0_bpe = 0;
    if (fmt == 0x77333072U || fmt == 0x42475241U) {
        r->tag = (fmt == 0x77333072U) ? "w30" : "BGR";
        p0_off = s->offset; p0_bpr = s->bytesPerRow;
        p0_w = s->width; p0_h = s->height; p0_bpe = s->bytesPerElement;
        if (p0_bpe != 4 || !wk_plane_in_bounds(s->allocSize, p0_off, p0_bpr, p0_w, p0_h, 4)) return;
    } else if (fmt == 0x62336138U && s->planeCount >= 2) {
        r->tag = "b3a8";
        const struct yukino_surface_plane *p0 = &s->planes[0];
        const struct yukino_surface_plane *p1 = &s->planes[1];
        p0_off = p0->offset; p0_bpr = p0->bytesPerRow;
        p0_w = p0->width; p0_h = p0->height; p0_bpe = p0->bytesPerElement;
        if (p0_bpe != 4 || !wk_plane_in_bounds(s->allocSize, p0_off, p0_bpr, p0_w, p0_h, 4)) return;
        if (p1->bytesPerElement == 1 &&
            wk_plane_in_bounds(s->allocSize, p1->offset, p1->bytesPerRow, p1->width, p1->height, 1)) {
            const uint8_t *abase = (const uint8_t *)(va + p1->offset);
            uint32_t ays[3] = { p1->height / 5, p1->height / 2, (p1->height * 4) / 5 }, acx = p1->width / 2;
            for (int i = 0; i < 3; ++i) r->a[i] = abase[(size_t)ays[i] * p1->bytesPerRow + acx];
            uint32_t anz = 0;
            for (uint32_t gy = 0; gy < 8; ++gy) {
                uint32_t y = ((gy * 2 + 1) * p1->height) / 16;
                for (uint32_t gx = 0; gx < 8; ++gx) {
                    uint32_t x = ((gx * 2 + 1) * p1->width) / 16;
                    if (abase[(size_t)y * p1->bytesPerRow + x] != 0) ++anz;
                }
            }
            r->anz = anz;
            r->has_alpha = true;
        }
    } else {
        return;
    }

    const uint8_t *base = (const uint8_t *)(va + p0_off);
    uint32_t ys[3] = { p0_h / 5, p0_h / 2, (p0_h * 4) / 5 }, cx = p0_w / 2;
    for (int i = 0; i < 3; ++i) {
        uint32_t px; memcpy(&px, base + (size_t)ys[i] * p0_bpr + (size_t)cx * 4, 4);
        r->rgb[i] = wk_px_rgb(fmt, px);
    }
    uint32_t h = 2166136261U, uniq[8], un = 0, nz = 0;
    for (uint32_t gy = 0; gy < 8; ++gy) {
        uint32_t y = ((gy * 2 + 1) * p0_h) / 16;
        for (uint32_t gx = 0; gx < 8; ++gx) {
            uint32_t x = ((gx * 2 + 1) * p0_w) / 16;
            uint32_t px; memcpy(&px, base + (size_t)y * p0_bpr + (size_t)x * 4, 4);
            if (px != 0) ++nz;
            uint32_t c = wk_px_rgb(fmt, px);
            h = (h ^ c) * 16777619U;
            bool seen = false;
            for (uint32_t k = 0; k < un; ++k) if (uniq[k] == c) { seen = true; break; }
            if (!seen && un < 8) uniq[un++] = c;
        }
    }
    r->h = h; r->u = un; r->nz = nz; r->valid = true;
}
static void wk_log_ev(char ev, YukinoSurface *s, uint32_t extra, bool sample)
{
    if (!s || !wk_sid_has(s->id)) return;
    if (__atomic_add_fetch(&wk_log_cnt, 1, __ATOMIC_RELAXED) > 160) return;
    char nm[32]; proc_selfname(nm, sizeof(nm));
    int pid = proc_selfpid();
    if (sample) {
        struct wk_digest_res r;
        wk_surf_digest(s, &r);
        if (!r.valid) {
            IOLog("YN:w %c %s[%d] %u unk %u %x/%u\n",
                ev, nm, pid, s->id, extra, s->pixelFormat, s->planeCount);
        } else {
            IOLog("YN:w %c %s[%d] %u %s %u %06x/%06x/%06x %u/%u %08x %x/%x/%x/%u\n",
                ev, nm, pid, s->id, r.tag, extra,
                r.rgb[0], r.rgb[1], r.rgb[2], r.u, r.nz, r.h,
                r.a[0], r.a[1], r.a[2], r.anz);
        }
    } else {
        IOLog("YN:w %c %s[%d] %u %x %u\n", ev, nm, pid, s->id, s->pixelFormat, extra);
    }
}

static uint64_t yukino_surf_logged;      /* selectors / traps already logged (< 64) */

static void
yukino_surf_log_once(const char *what, uint32_t n)
{
	uint32_t bit = (what[0] == 't' ? 48 : 0) + n;
	if (bit >= 64 || (__atomic_fetch_or(&yukino_surf_logged,1ULL<<bit,__ATOMIC_RELAXED)&(1ULL<<bit))) {
		return;
	}
	char name[32];
	proc_selfname(name, sizeof(name));
	IOLog("YN:SF %s %s %u\n", name, what, n);
}

bool
IOSurfaceRootUserClient::initWithTask(task_t owningTask, void *securityID, UInt32 type)
{
	if (type || !owningTask || !IOUserClient::initWithTask(owningTask, securityID, type)) {
		return false;
	}
	fTask = owningTask;
	fLock = IOLockAlloc();
	fRefs = OSArray::withCapacity(16);
	return fLock != NULL && fRefs != NULL;
}

void
IOSurfaceRootUserClient::free()
{
	OSSafeReleaseNULL(fRefs);
	if (fLock != NULL) {
		IOLockFree(fLock);
		fLock = NULL;
	}
	IOUserClient::free();
}

IOReturn
IOSurfaceRootUserClient::clientClose(void)
{
	IOLockLock(fLock);
	fRefs->flushCollection();
	IOLockUnlock(fLock);
	terminate();
	return kIOReturnSuccess;
}

/* Lock held. */
YukinoSurfaceRef *
IOSurfaceRootUserClient::findRef(uint32_t id, unsigned int *index)
{
	for (unsigned int i = 0; i < fRefs->getCount(); i++) {
		YukinoSurfaceRef *ref = (YukinoSurfaceRef *)fRefs->getObject(i);
		if (ref->surface->id == id) {
			if (index != NULL) {
				*index = i;
			}
			return ref;
		}
	}
	return NULL;
}

/*
 * Count one more create/lookup of s by this client, mapping it into the
 * task the first time. The mapping owns a strong surface reference.
 *
 * A lookup of a surface this client already has maps nothing and counts
 * nothing (*existing): IOSurface.framework then gets base address -1 in the
 * lock result and reuses its cached IOSurfaceClient. Counting it instead
 * made the framework build a second client for the same id; releasing that
 * one (traps 4 + 5) unmapped the memory under the first (backboardd
 * snapshot crash in CGDataProviderCreateWithData).
 */
IOReturn
IOSurfaceRootUserClient::addRef(YukinoSurface *s, YukinoSurfaceRef **refOut, bool *existing)
{
	*existing = false;
	IOLockLock(fLock);
	YukinoSurfaceRef *ref = findRef(s->id, NULL);
	if (ref != NULL && ref->surface == s) {
		ref->retain();
		IOLockUnlock(fLock);
		*refOut = ref;
		*existing = true;
		return kIOReturnSuccess;
	}
	IOLockUnlock(fLock);

	ref = OSTypeAlloc(YukinoSurfaceRef);
	if (ref == NULL || !ref->init()) {
		OSSafeReleaseNULL(ref);
		return kIOReturnNoMemory;
	}
	s->retain();
	ref->surface = s;
	ref->count = 1;
	ref->data = s->memory->createMappingInTask(fTask, 0, kIOMapAnywhere | s->mapCache);
	ref->state = s->state->createMappingInTask(fTask, 0, kIOMapAnywhere | kIOMapReadOnly);
	if (ref->data == NULL || ref->state == NULL) {
		ref->release();
		return kIOReturnVMError;
	}
	IOLockLock(fLock);
	YukinoSurfaceRef *raced = findRef(s->id, NULL);
	if (raced != NULL && raced->surface == s) {
		/* Another thread mapped it meanwhile: count there, drop ours. */
		raced->retain();
		*existing=true;
		IOLockUnlock(fLock);
		ref->release();
		*refOut = raced;
		return kIOReturnSuccess;
	}
	if(!fRefs->setObject(ref)){
		IOLockUnlock(fLock);ref->release();return kIOReturnNoMemory;
	}
	IOLockUnlock(fLock);
	/* Creation retain belongs to returnSurface until result serialization. */
	*refOut = ref;
	return kIOReturnSuccess;
}

static void
put32(uint8_t *p, uint32_t off, uint32_t v)
{
	memcpy(p + off, &v, 4);
}

static void
put64(uint8_t *p, uint32_t off, uint64_t v)
{
	memcpy(p + off, &v, 8);
}

/* IOSurface.framework's lock result (copied to IOSurfaceClient + 0x68). */
static void
yukino_surface_fill_result(YukinoSurface *s, YukinoSurfaceRef *ref, uint8_t *out)
{
	bzero(out, YUKINO_SURFACE_RESULT_SIZE);
	put64(out, 0x00, ref->data->getAddress());
	put64(out, 0x08, ref->state->getAddress());
	put64(out, 0x10, ref->state->getAddress() + YUKINO_SURFACE_TIMESTAMPS);
	put32(out, 0x18, s->id);
	put32(out, 0x1c, s->allocSize);
	put32(out, 0x20, s->width);
	put32(out, 0x24, s->height);
	put32(out, 0x28, s->bytesPerRow);
	put32(out, 0x2c, s->offset);
	put32(out, 0x30, s->pixelFormat);
	put32(out, 0x34, s->allocSize);
	put32(out, 0x38, s->planeCount);
	memcpy(out + 0x40, &s->bytesPerElement, 2);
	out[0x42] = s->elementWidth;
	out[0x43] = s->elementHeight;
	put32(out, 0x44, s->cacheMode);
	put32(out, 0x50, s->parentID);
	put32(out, 0x54, 1);
	for (uint32_t i = 0; i < s->planeCount; i++) {
		uint8_t *p = out + 0x68 + i * 0x80;
		const struct yukino_surface_plane *pl = &s->planes[i];
		put32(p, 0x00, pl->width);
		put32(p, 0x04, pl->height);
		put32(p, 0x10, pl->bytesPerRow);
		put32(p, 0x0c, pl->offset);
		put32(p, 0x14, pl->size);
		memcpy(p + 0x18, &pl->bytesPerElement, 2);
		p[0x1a] = pl->elementWidth;
		p[0x1b] = pl->elementHeight;
	}
}

static IOReturn
yukino_struct_out(IOExternalMethodArguments *args, const void *buf, uint32_t len)
{
	if (args->structureOutputDescriptor != NULL) {
		if (len > args->structureOutputDescriptor->getLength()) {
			return kIOReturnNoSpace;
		}
		if(args->structureOutputDescriptor->writeBytes(0,buf,len)!=len)return kIOReturnVMError;
		args->structureOutputDescriptorSize = len;
		return kIOReturnSuccess;
	}
	if (args->structureOutput == NULL || len > args->structureOutputSize) {
		return kIOReturnNoSpace;
	}
	memcpy(args->structureOutput, buf, len);
	args->structureOutputSize = len;
	return kIOReturnSuccess;
}

/* Map s for this client and answer with its lock result. Caller retains s. */
IOReturn
IOSurfaceRootUserClient::returnSurface(YukinoSurface *s, IOExternalMethodArguments *args)
{
	YukinoSurfaceRef *ref = NULL;
	bool existing = false;
	IOReturn ret = addRef(s, &ref, &existing);
	if (ret != kIOReturnSuccess) {
		return ret;
	}
	uint8_t *out = (uint8_t *)IOMallocZeroData(YUKINO_SURFACE_RESULT_SIZE);
	if (out == NULL) {
		ret = kIOReturnNoMemory;
	} else {
		yukino_surface_fill_result(s, ref, out);
			if (!existing && wk_diag_enabled() && s->pixelFormat == 0x62336138U &&
			    s->planeCount >= 2 && s->width >= 256 && s->height >= 256 &&
			    __atomic_fetch_add(&wk_b3a8_desc_cnt, 1, __ATOMIC_RELAXED) < 2) {
				for (uint32_t pi = 0; pi < 2; pi++) {
					uint32_t sbpr = 0;
					memcpy(&sbpr, out + 0x68 + pi * 0x80 + 0x10, 4);
					const struct yukino_surface_plane *pl = &s->planes[pi];
					IOLog("YN:P%u %u %ux%u %u %u(%u) %u %u/%u\n",
					    pi, s->id, pl->width, pl->height, pl->offset,
					    pl->bytesPerRow, sbpr, pl->size, pl->bytesPerElement, s->allocSize);
				}
			}
		if (existing) {
			put64(out, 0x00, ~0ULL);        /* "already yours": use the cached client */
		}
		ret = yukino_struct_out(args, out, YUKINO_SURFACE_RESULT_SIZE);
		IOFreeData(out, YUKINO_SURFACE_RESULT_SIZE);
	}
	ref->release();
	if (ret != kIOReturnSuccess && !existing) {
		/* The caller never learns the id: undo this create/lookup. */
		trapRelease((void *)(uintptr_t)s->id, NULL, NULL, NULL, NULL, NULL);
	}
	return ret;
}

IOReturn
IOSurfaceRootUserClient::create(IOExternalMethodArguments *args)
{
	const char *buf = (const char *)args->structureInput;
	uint32_t len = args->structureInputSize;
	if(len>YUKINO_SURFACE_MAX_PROPS)return kIOReturnBadArgument;
	char *copy = NULL;
	IOReturn ret;

	if (args->structureInputDescriptor != NULL) {
		if(args->structureInputDescriptor->getLength()>YUKINO_SURFACE_MAX_PROPS)return kIOReturnBadArgument;
		len = (uint32_t)args->structureInputDescriptor->getLength();
		if (len == 0 || len > YUKINO_SURFACE_MAX_PROPS) {
			return kIOReturnBadArgument;
		}
		YukinoUserMemory input(args->structureInputDescriptor, kIODirectionOut);
		if (input.status() != kIOReturnSuccess) return input.status();
		copy = (char *)IOMallocData(len);
		if (copy == NULL) {
			return kIOReturnNoMemory;
		}
		if(args->structureInputDescriptor->readBytes(0,copy,len)!=len){IOFreeData(copy,len);return kIOReturnVMError;}
		buf = copy;
	}
	OSObject *obj = (buf != NULL && len > 0) ? OSUnserializeXML(buf, len) : NULL;
	if (copy != NULL) {
		IOFreeData(copy, len);
	}
	OSDictionary *props = OSDynamicCast(OSDictionary, obj);
	if (props == NULL) {
		OSSafeReleaseNULL(obj);
		IOLog("YN:SF bad %u\n", len);
		return kIOReturnBadArgument;
	}

	YukinoSurface *s = yukino_surface_alloc();
	if (s == NULL) {
		props->release();
		return kIOReturnNoMemory;
	}
	s->parentID = args->scalarInputCount > 0 ? (uint32_t)args->scalarInput[0] : 0;
	ret = yukino_surface_layout(s, props);
	if (ret == kIOReturnSuccess) {
        ret=yukino_surface_storage(s);
	}
	if (ret != kIOReturnSuccess || __atomic_fetch_add(&yukino_surface_creates_logged,1,__ATOMIC_RELAXED)<64) {
		char name[32];
		proc_selfname(name, sizeof(name));
		IOLog("YN:SF %s %u %ux%u %x %u/%u p%u z%u k%u %x\n",
		    name, s->id, s->width, s->height, s->pixelFormat, s->bytesPerElement,
		    s->bytesPerRow, s->planeCount, s->allocSize, props->getCount(), ret);
	}
	props->release();
	if (ret != kIOReturnSuccess) {
		s->release();
		return ret;
	}
	if (wk_diag_enabled() && s->width >= 256 && s->height >= 256) { char wnm[32]; proc_selfname(wnm, sizeof(wnm));
	  if (!strncmp(wnm, "com.apple.WebKit.", 17) && (wnm[17] == 'G' || wnm[17] == 'W')) { wk_sid_add(s->id); wk_log_ev('C', s, s->width, false); }
	}
	ret = returnSurface(s, args);   /* maps or reuses the creator's surface */
	s->release();
	return ret;
}

static YukinoSurface *yukino_surface_held(IOLock *,OSArray *,uint32_t);

/* iOS 16.7 attachment wire ABI: normal values + generation and bulk fields in
 * the read-only state page. No user pointer or arbitrary state-page offset is
 * accepted. A client must already own a mapping of the named surface. */
IOReturn
IOSurfaceRootUserClient::attachments(uint32_t selector,IOExternalMethodArguments *a)
{
    if(a->structureInputDescriptor || !a->structureInput || a->structureInputSize<8 ||
       a->structureInputSize>YUKINO_SURFACE_MAX_PROPS)return kIOReturnBadArgument;
    const uint8_t *in=(const uint8_t *)a->structureInput;uint32_t id;
    if(selector==27){if(a->structureInputSize!=0x88)return kIOReturnBadArgument;memcpy(&id,in+0x80,4);}
    else memcpy(&id,in,4);
    YukinoSurface *s=yukino_surface_held(fLock,fRefs,id);
    if(!s)return kIOReturnNotFound;
    IOReturn status=kIOReturnSuccess;OSObject *object=NULL;
    if(selector==9){object=OSUnserializeXML((const char *)in+8,a->structureInputSize-8);
        if(!object){s->release();return kIOReturnBadArgument;}}
    IOLockLock(yukino_surface_lock);
    uint8_t *state=(uint8_t *)s->state->getBytesNoCopy();uint32_t generation;
    memcpy(&generation,state+0x20,4);
    if(selector==27){
        uint64_t valid,mask;memcpy(&valid,in+0x70,8);memcpy(&mask,in+0x78,8);
        const unsigned offsets[]={0,32,48,56,57,58,59,60,61,62,63,64,88,92,100};
        const unsigned sizes[]={32,16,8,1,1,1,1,1,1,1,1,24,4,8,1};
        if(valid>0x70 || mask&~0x7fffULL)status=kIOReturnBadArgument;
        for(unsigned i=0;status==kIOReturnSuccess && i<15;++i)
            if((mask&(1ULL<<i)) && offsets[i]+sizes[i]>valid)status=kIOReturnBadArgument;
        if(status==kIOReturnSuccess)for(unsigned i=0;i<15;++i)
            if(mask&(1ULL<<i))memcpy(state+0x30+offsets[i],in+offsets[i],sizes[i]);
    }else if(selector==10){
        OSSerialize *serial=OSSerialize::withCapacity(256);
        if(!serial || !s->values->serialize(serial) || serial->getLength()>YUKINO_SURFACE_MAX_PROPS-8)
            status=kIOReturnNoMemory;
        else{
            unsigned size=serial->getLength()+8;uint8_t *out=(uint8_t *)IOMallocZeroData(size);
            if(!out)status=kIOReturnNoMemory;
            else{memcpy(out+4,&generation,4);memcpy(out+8,serial->text(),size-8);
                status=yukino_struct_out(a,out,size);IOFreeData(out,size);}
        }
        OSSafeReleaseNULL(serial);
    }else{
        OSDictionary *next=OSDictionary::withDictionary(s->values);
        if(!next)status=kIOReturnNoMemory;
        else if(selector==9){
            OSArray *array=OSDynamicCast(OSArray,object);
            OSString *key=array && array->getCount()==2 ? OSDynamicCast(OSString,array->getObject(1)):NULL;
            OSDictionary *dict=array && array->getCount()==1 ? OSDynamicCast(OSDictionary,array->getObject(0)):NULL;
            if(key && key->getLength()<=128){if(!next->setObject(key,array->getObject(0)))status=kIOReturnNoMemory;}
            else if(dict){if(!next->merge(dict))status=kIOReturnNoMemory;}
            else status=kIOReturnBadArgument;
        }else if(selector==11){
            const char *key=(const char *)in+8;unsigned length=a->structureInputSize-8;
            if(!length || length>129 || key[length-1] || strnlen(key,length)!=length-1)status=kIOReturnBadArgument;
            else if(length==1)next->flushCollection();else next->removeObject(key);
        }
        OSSerialize *serial=status==kIOReturnSuccess ? OSSerialize::withCapacity(256):NULL;
        if(status==kIOReturnSuccess && (!serial || next->getCount()>256 || !next->serialize(serial) ||
                                      serial->getLength()>YUKINO_SURFACE_MAX_PROPS-8))status=kIOReturnNoMemory;
        if(status==kIOReturnSuccess){
            generation=(generation+2)|1;uint32_t size=serial->getLength();
            memcpy(state+0x20,&generation,4);memcpy(state+0x28,&size,4);
            OSSafeReleaseNULL(s->values);s->values=next;next=NULL;
            status=yukino_struct_out(a,&generation,4);
        }
        OSSafeReleaseNULL(serial);OSSafeReleaseNULL(next);
    }
    IOLockUnlock(yukino_surface_lock);OSSafeReleaseNULL(object);s->release();return status;
}

IOReturn
IOSurfaceRootUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args,
    __unused IOExternalMethodDispatch *dispatch, __unused OSObject *target,
    __unused void *reference)
{
	if(!args || args->asyncWakePort || args->scalarInputCount>8 || args->scalarOutputCount>8 ||
           (args->scalarInputCount && !args->scalarInput) || (args->scalarOutputCount && !args->scalarOutput) ||
           args->structureOutputSize>YUKINO_SURFACE_MAX_PROPS ||
           (args->structureOutputDescriptor && args->structureOutputDescriptor->getLength()>YUKINO_SURFACE_MAX_PROPS))return kIOReturnBadArgument;
        YukinoUserMemory output(args->structureOutputDescriptor, kIODirectionIn);
        if (output.status() != kIOReturnSuccess) return output.status();
        uint64_t arg0 = args->scalarInputCount > 0 ? args->scalarInput[0] : 0;

	switch (selector) {
	case 9:case 10:case 11:case 27:return attachments(selector,args);
	case kYukinoSurfaceLimits: {
		uint8_t limits[0x18] = { 0 };
		put32(limits, 0x0, YUKINO_SURFACE_ROW_ALIGN - 1);
		put32(limits, 0x4, YUKINO_SURFACE_ROW_ALIGN - 1);
		limits[0x16] = 1;
		yukino_surf_log_once("sel", selector);
		return yukino_struct_out(args, limits, sizeof(limits));
	}
	case kYukinoSurfaceCreate:
		return create(args);
	case kYukinoSurfaceLookup: {
		YukinoSurface *s = yukino_surface_copy((uint32_t)arg0);
		IOReturn ret = kIOReturnNotFound;
		if (s != NULL) {
			if (wk_diag_enabled() && wk_sid_has(s->id)) wk_log_ev('L', s, *yukino_surface_seed(s), true);
			ret = returnSurface(s, args);
			s->release();
		}
		yukino_surf_log_once("sel", selector);
		return ret;
	}
	case kYukinoSurfaceLookupFromPort: {
		OSObject *obj = NULL;
		IOReturn ret = IOUserClient::copyObjectForPortNameInTask(fTask, (mach_port_name_t)arg0, &obj);
		YukinoSurface *s = OSDynamicCast(YukinoSurface, obj);
		if (ret == kIOReturnSuccess) {
			if (wk_diag_enabled() && s != NULL && wk_sid_has(s->id)) wk_log_ev('L', s, *yukino_surface_seed(s), true);
			ret = s != NULL ? returnSurface(s, args) : kIOReturnBadArgument;
		}
		OSSafeReleaseNULL(obj);
		yukino_surf_log_once("sel", selector);
		return ret;
	}
	case kYukinoSurfaceCreatePort: {
		YukinoSurface *s = yukino_surface_copy((uint32_t)arg0);
		if (s == NULL || args->scalarOutputCount < 1) {
			OSSafeReleaseNULL(s);
			return kIOReturnNotFound;
		}
		if (wk_diag_enabled() && wk_sid_has(s->id)) wk_log_ev('P', s, selector, false);
		args->scalarOutput[0] = yukino_surface_port_in_task(s, fTask);
		args->scalarOutputCount = 1;
		s->release();
		yukino_surf_log_once("sel", selector);
		return kIOReturnSuccess;
	}
	default:
                yukino_surf_log_once("unsupported",selector);
                return kIOReturnUnsupported;
	}
}

IOReturn
IOSurfaceRootUserClient::changeUse(uint32_t id,unsigned category,bool increment)
{
    if(category>1)return kIOReturnBadArgument;
    IOLockLock(fLock);
    YukinoSurfaceRef *ref=findRef(id,NULL);
    IOReturn ret=kIOReturnNotFound;
    if(ref){
        unsigned bit=1U<<category;
        if(((ref->useCategories&bit)!=0)==increment)ret=kIOReturnBadArgument;
        else if(lk_surface_use_adjust(yukino_surface_use(ref->surface),category,increment ? 1:-1))
            ret=kIOReturnBadArgument;
        else {ref->useCategories^=bit;ret=kIOReturnSuccess;}
    }
    IOLockUnlock(fLock);
    return ret;
}

IOReturn IOSurfaceRootUserClient::trapIncrementUse(void *id,void *category,void *,void *,void *,void *)
{return changeUse((uint32_t)(uintptr_t)id,(unsigned)(uintptr_t)category,true);}
IOReturn IOSurfaceRootUserClient::trapDecrementUse(void *id,void *category,void *,void *,void *,void *)
{return changeUse((uint32_t)(uintptr_t)id,(unsigned)(uintptr_t)category,false);}

static IOReturn
yukino_surface_seed_out(YukinoSurface *s, void *seedOut, bool bump)
{
	uint32_t seed = bump ? OSIncrementAtomic((volatile SInt32 *)yukino_surface_seed(s)) + 1 :
	    *yukino_surface_seed(s);
	if (seedOut != NULL && copyout_atomic32(seed, (user_addr_t)seedOut) != 0) {
		return kIOReturnBadArgument;
	}
	return kIOReturnSuccess;
}

/* Retained surface this client created or looked up, or NULL. */
static YukinoSurface *
yukino_surface_held(IOLock *lock, OSArray *refs, uint32_t id)
{
	YukinoSurface *s = NULL;
	IOLockLock(lock);
	for (unsigned int i = 0; i < refs->getCount(); i++) {
		YukinoSurfaceRef *ref = (YukinoSurfaceRef *)refs->getObject(i);
		if (ref->surface->id == id) {
			s = ref->surface;
			s->retain();
			break;
		}
	}
	IOLockUnlock(lock);
	return s;
}

IOReturn
IOSurfaceRootUserClient::trapLock(void *id, __unused void *options, void *seedOut,
    void *, void *, void *)
{
	YukinoSurface *s = yukino_surface_held(fLock, fRefs, (uint32_t)(uintptr_t)id);
	if (s == NULL) {
		return kIOReturnNotFound;
	}
	IOReturn ret = yukino_surface_seed_out(s, seedOut, false);
	s->release();
	return ret;
}

IOReturn
IOSurfaceRootUserClient::trapUnlock(void *id, void *options, void *seedOut,
    void *, void *, void *)
{
	YukinoSurface *s = yukino_surface_held(fLock, fRefs, (uint32_t)(uintptr_t)id);
	if (s == NULL) {
		return kIOReturnNotFound;
	}
	bool wr = !((uintptr_t)options & kIOSurfaceLockReadOnly);
	IOReturn ret = yukino_surface_seed_out(s, seedOut, wr);
	if (wk_diag_enabled() && wr && ret == kIOReturnSuccess && wk_sid_has(s->id)) wk_log_ev('U', s, *yukino_surface_seed(s), true);
	s->release();
	return ret;
}

IOReturn
IOSurfaceRootUserClient::trapRelease(void *id, void *, void *, void *, void *, void *)
{
	unsigned int index;
	IOLockLock(fLock);
	YukinoSurfaceRef *ref = findRef((uint32_t)(uintptr_t)id, &index);
	YukinoSurface *rs = NULL;
	if (ref != NULL && --ref->count == 0) {
		if (wk_diag_enabled() && wk_sid_has(ref->surface->id)) { rs = ref->surface; rs->retain(); }
		fRefs->removeObject(index);     /* unmaps and drops the mapping reference */
	}
	IOLockUnlock(fLock);
	if (rs) { wk_log_ev('R', rs, 0, false); rs->release(); }
	return ref != NULL ? kIOReturnSuccess : kIOReturnNotFound;
}

static IOExternalTrap yukino_surface_traps[] = {
	[kYukinoSurfaceTrapIncrementUse]  = { NULL, (IOTrap) & IOSurfaceRootUserClient::trapIncrementUse },
	[kYukinoSurfaceTrapDecrementUse]  = { NULL, (IOTrap) & IOSurfaceRootUserClient::trapDecrementUse },
	[kYukinoSurfaceTrapLock]          = { NULL, (IOTrap) & IOSurfaceRootUserClient::trapLock },
	[kYukinoSurfaceTrapUnlock]        = { NULL, (IOTrap) & IOSurfaceRootUserClient::trapUnlock },
	[kYukinoSurfaceTrapRelease]       = { NULL, (IOTrap) & IOSurfaceRootUserClient::trapRelease },
	[kYukinoSurfaceTrapReleaseFailed] = { NULL, (IOTrap) & IOSurfaceRootUserClient::trapRelease },
};

IOExternalTrap *
IOSurfaceRootUserClient::getTargetAndTrapForIndex(IOService **targetP, UInt32 index)
{
	if (index >= sizeof(yukino_surface_traps) / sizeof(yukino_surface_traps[0])) {
		yukino_surf_log_once("trap", index);
		return NULL;
	}
	yukino_surf_log_once("trap", index);
	*targetP = this;
	return &yukino_surface_traps[index];
}
#pragma clang attribute pop
#endif /* YUKINO */
