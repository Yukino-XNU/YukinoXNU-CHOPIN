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
 * Built-in IOMobileFramebuffer using the platform's validated inherited
 * framebuffer and present callback, driven by CoreAnimation's CPU renderer.
 *
 * IOMobileFramebuffer.framework (iOS 16.7) counts /arm-io children with
 * device_type "display-subsystem", waits for that many services matching
 * IOServiceMatching("IOMobileFramebuffer"), opens each with type 0 and
 * reads canvas-width/canvas-height from the service's provider. The class
 * here (AppleCLCD, an IOMobileFramebuffer) matches the /arm-io/disp0 nub.
 *
 * User client selectors used by CoreAnimation:
 *   3  GetLayerDefaultSurface [layer, ?] -> [IOSurface port name]
 *   4  SwapBegin -> [swap id]
 *   5  SwapEnd, struct 0x46c: +0x50 swap id, +0x54 IOSurface id per layer
 *      (4 layers), +0x64 rect a / +0xc4 rect b per layer (int x,y,w,h),
 *      +0x104 enabled layer mask
 *   6  SwapWait, 7 GetID, 8 GetDisplaySize -> [w, h],
 *   12 RequestPowerChange [state]: 0 = display off (backboardd, power
 *      button / auto-lock), else on. Off fades the panel out over a few
 *      vsyncs (halving each pixel) and keeps it black until on again;
 *      the panel itself stays powered (AMOLED black pixels are off).
 *   18 IsMainDisplay,
 *   28 GetDotPitch, 72 Enable/DisableNotifications [func, refcon, type, 0]
 * Unknown methods return unsupported; no hardware GPU is advertised.
 *
 * SwapEnd copies the enabled layers' surfaces into the panel memory (no
 * scaling, CPU copy). Vsync (notification type 5) is a 60 Hz timer that
 * sends (count, mach_absolute_time, 0) as 32-bit halves to clients that
 * enabled it, through the port they registered (IOConnectSetNotificationPort).
 *
 * A separate cached IOSurface is returned as the default framebuffer surface.
 * Userspace never renders into the scanout modified by display-off fading.
 * Native VC yields after the first presented
 * graphics frame and resumes for a kernel panic.
 */
#include "lk/xnu_surface.h"
#include <lk/xnu_frame_refs.h>
#include <lk/xnu_swap.h>

extern "C" {
#include <lk/xnu_console.h>
#include <lk/fb_blit.h>
#include <lk/xnu_touch.h>
#include <lk/xnu_power.h>
#include <lk/xnu_viewport.h>
extern unsigned char iso_font[256*16];
extern uint32_t processor_avail_count;
void yukino_cpu_debug_status(uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *, int32_t *);
void yukino_storage_debug_status(uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint64_t *, uint64_t *);
void yukino_wd_debug_status(uint32_t *, uint32_t *, char *, size_t);
int yukino_pwrap_read16(uint32_t addr, uint16_t *out);
int yukino_pwrap_write16(uint32_t addr, uint16_t val);
void pearl_usb_probe(void);
void pearl_usb_debug_status(uint32_t *, uint32_t *, int32_t *, uint32_t *, uint32_t *);
void pearl_usb_enum_status(uint32_t *out);
}

#if defined(YUKINO_EXPERIMENTAL_CLANG)
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/system.h>
#include <pexpert/pexpert.h>
#include <kern/clock.h>
#include <sys/proc.h>
extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);

/* Last crash stays visible on screen in diagnostic builds. Formatting runs
 * outside uiCrashLock; no device/file I/O runs on the crashing thread. */
static IOLock *uiCrashLock;
static bool cpuHudEnabled = true;
static bool usbProbed = false;
static bool usbProbeActive = false;
static uint32_t usbSts1, usbSts2, usbHwId, usbSubId;
static uint32_t usbCgPre, usbCgPost, usbTop9Pre, usbTop9Post, usbTop10Pre, usbTop10Post;

static void __attribute__((minsize)) mt6893ProbeUsb0(void)
{
    uint32_t probe = 1;
    PE_parse_boot_argn("yukino-usb-probe", &probe, sizeof(probe));
    if (!probe)
        return;

    usbProbeActive = true;
    vm_offset_t topVa = ml_io_map(0x10000000ULL, 0x1000ULL);
    vm_offset_t infraVa = ml_io_map(0x10001000ULL, 0x1000ULL);
    vm_offset_t usbVa = ml_io_map(0x11200000ULL, 0x4000ULL);
    if (!topVa || !infraVa || !usbVa)
        return;

    /* Un-gate topckgen parent muxes if PDN bit is set (CLK_CFG_9[31], CLK_CFG_10[7]) */
    volatile uint32_t *cfg9 = (volatile uint32_t *)(topVa + 0x0a0U);
    volatile uint32_t *cfg9Clr = (volatile uint32_t *)(topVa + 0x0a8U);
    volatile uint32_t *cfg10 = (volatile uint32_t *)(topVa + 0x0b0U);
    volatile uint32_t *cfg10Clr = (volatile uint32_t *)(topVa + 0x0b8U);
    usbTop9Pre = *cfg9;
    usbTop10Pre = *cfg10;
    if (usbTop9Pre & (1U << 31)) {
        *cfg9Clr = (1U << 31);
        __asm__ volatile("dsb sy" ::: "memory");
    }
    if (usbTop10Pre & (1U << 7)) {
        *cfg10Clr = (1U << 7);
        __asm__ volatile("dsb sy" ::: "memory");
    }
    usbTop9Post = *cfg9;
    usbTop10Post = *cfg10;

    /* Un-gate infracfg_ao MODULE_SW_CG_2: SSUSB_CG (bit 1) & SSUSB_XHCI_CG (bit 31), sta==0 means enabled */
    volatile uint32_t *cg2Clr = (volatile uint32_t *)(infraVa + 0x0a8U);
    volatile uint32_t *cg2Sta = (volatile uint32_t *)(infraVa + 0x0acU);
    const uint32_t usbCgMask = (1U << 1) | (1U << 31);
    usbCgPre = *cg2Sta;
    *cg2Clr = usbCgMask;
    __asm__ volatile("dsb sy" ::: "memory");
    for (int i = 0; i < 20; ++i) {
        usbCgPost = *cg2Sta;
        if ((usbCgPost & usbCgMask) == 0U)
            break;
        IODelay(10);
        *cg2Clr = usbCgMask;
        __asm__ volatile("dsb sy" ::: "memory");
    }

    /* IPPC (0x11203e00) power-on & device-mode wakeup sequence */
    volatile uint32_t *ipCtrl0 = (volatile uint32_t *)(usbVa + 0x3e00U);
    volatile uint32_t *ipCtrl2 = (volatile uint32_t *)(usbVa + 0x3e08U);
    volatile uint32_t *ipSts1 = (volatile uint32_t *)(usbVa + 0x3e10U);
    volatile uint32_t *ipSts2 = (volatile uint32_t *)(usbVa + 0x3e14U);
    volatile uint32_t *u2Ctrl0 = (volatile uint32_t *)(usbVa + 0x3e50U);
    volatile uint32_t *devRst = (volatile uint32_t *)(usbVa + 0x3e98U);
    volatile uint32_t *hwIdReg = (volatile uint32_t *)(usbVa + 0x3ea0U);
    volatile uint32_t *subIdReg = (volatile uint32_t *)(usbVa + 0x3ea4U);

    uint32_t preCtrl0 = *ipCtrl0, preCtrl2 = *ipCtrl2;
    uint32_t preSts1 = *ipSts1, preSts2 = *ipSts2;
    bool alreadyActive = ((preCtrl2 & (1U << 0)) == 0U &&
        (preSts1 & (1U << 10)) != 0U && (preSts2 & (1U << 0)) != 0U);

    if (!alreadyActive) {
        *ipCtrl0 = preCtrl0 | (1U << 0);
        __asm__ volatile("dsb sy" ::: "memory");
        IODelay(10);
        *ipCtrl0 = preCtrl0 & ~(1U << 0);
        __asm__ volatile("dsb sy" ::: "memory");

        uint32_t rstVal = *devRst;
        *devRst = rstVal | (1U << 0);
        __asm__ volatile("dsb sy" ::: "memory");
        IODelay(10);
        *devRst = rstVal & ~(1U << 0);
        __asm__ volatile("dsb sy" ::: "memory");

        *ipCtrl2 = (*ipCtrl2) & ~(1U << 0);
        __asm__ volatile("dsb sy" ::: "memory");

        uint32_t u2 = *u2Ctrl0;
        u2 &= ~((1U << 0) | (1U << 1) | (1U << 2));
        u2 |= (1U << 7) | (1U << 11) | (1U << 12);
        *u2Ctrl0 = u2;
        __asm__ volatile("dsb sy" ::: "memory");

        for (int i = 0; i < 200; ++i) {
            usbSts1 = *ipSts1;
            usbSts2 = *ipSts2;
            if ((usbSts1 & (1U << 10)) != 0U && (usbSts2 & (1U << 0)) != 0U)
                break;
            IODelay(100);
        }
    }
    usbSts1 = *ipSts1;
    usbSts2 = *ipSts2;
    usbHwId = *hwIdReg;
    usbSubId = *subIdReg;

}
static bool cpuHudRetry;
static bool perfProbeEnabled = true;
static bool perfProbed = false;
static vm_offset_t perfApmixedVa, perfMcucfgVa, perfPmifVa;
static bool pmicProbed = false;
static int pmicV1Rc = -99, pmicV2Rc = -99, vsramRc = -99;
static uint8_t pmicV1Sel, pmicV1En, pmicV2Sel, pmicV2En;
static uint16_t vsramHwcid, vsramSwcid, vsramRgRaw, vsramCon0, vsramMon, vsramVosel1, vsramTrack0;
static uint32_t pmicV1Dbg, pmicV2Dbg;
static uint32_t a78OppReq;
static int a78OppStatus; /* 0=off, 1=applied, <0=aborted */

/* MT6893 PMIF SWINF_2 (ap_swinf_no=2 in chopin live.dts, mt6xxx_regs).
 * Strict read-only SPMI extended register long command (write bit 29 = 0). */
static int mt6893PmifWaitFsm(vm_offset_t base, uint32_t want, uint32_t *staOut)
{
    uint64_t t0 = mach_absolute_time(), limit = 0;
    nanoseconds_to_absolutetime(10000000ULL, &limit);
    uint32_t sta = 0;
    for (uint32_t n = 0; n < 200000U; ++n) {
        sta = *(volatile uint32_t *)(base + 0x0ca8U);
        if (((sta >> 1) & 7U) == want) {
            if (staOut) *staOut = sta;
            return 0;
        }
        if (mach_absolute_time() - t0 >= limit) break;
    }
    if (staOut) *staOut = sta;
    return -1;
}

static int __attribute__((minsize)) mt6893PmifRead8(vm_offset_t base, uint32_t slave, uint32_t addr, uint8_t *valOut, uint32_t *dbgOut)
{
    if (!base || !valOut || slave > 15U || addr > 0xffffU) return -10;
    uint32_t init = *(volatile uint32_t *)(base + 0x0000U);
    uint32_t iss = *(volatile uint32_t *)(base + 0x03b4U);
    if (!(init & 1U) || !(iss & 1U)) {
        if (dbgOut) *dbgOut = (init << 16) | (iss & 0xffffU);
        return -1;
    }
    uint32_t sta = 0;
    if (mt6893PmifWaitFsm(base, 0U, &sta)) {
        if (((sta >> 1) & 7U) == 6U) {
            __asm__ volatile("dmb oshst":::"memory");
            *(volatile uint32_t *)(base + 0x0ca4U) = 1U;
            __asm__ volatile("dsb osh":::"memory");
            if (mt6893PmifWaitFsm(base, 0U, &sta)) {
                if (dbgOut) *dbgOut = sta;
                return -2;
            }
        } else {
            if (dbgOut) *dbgOut = sta;
            return -2;
        }
    }
    __asm__ volatile("dmb oshst":::"memory");
    *(volatile uint32_t *)(base + 0x0c80U) = (3U << 30) | ((slave & 0xfU) << 24) | (addr & 0xffffU);
    __asm__ volatile("dsb osh":::"memory");
    if (mt6893PmifWaitFsm(base, 6U, &sta)) {
        if (dbgOut) *dbgOut = sta;
        return -3;
    }
    uint32_t rdata = *(volatile uint32_t *)(base + 0x0c94U);
    __asm__ volatile("dmb oshst":::"memory");
    *(volatile uint32_t *)(base + 0x0ca4U) = 1U;
    __asm__ volatile("dsb osh":::"memory");
    if (mt6893PmifWaitFsm(base, 0U, &sta)) {
        if (dbgOut) *dbgOut = sta;
        return -4;
    }
    *valOut = (uint8_t)(rdata & 0xffU);
    if (dbgOut) *dbgOut = rdata;
    return 0;
}

static int __attribute__((minsize)) mt6893PmifWrite8(vm_offset_t base, uint32_t slave, uint32_t addr, uint8_t val, uint32_t *dbgOut)
{
    if (!base || slave > 15U || addr > 0xffffU) return -10;
    uint32_t init = *(volatile uint32_t *)(base + 0x0000U);
    uint32_t iss = *(volatile uint32_t *)(base + 0x03b4U);
    if (!(init & 1U) || !(iss & 1U)) {
        if (dbgOut) *dbgOut = (init << 16) | (iss & 0xffffU);
        return -1;
    }
    uint32_t sta = 0;
    if (mt6893PmifWaitFsm(base, 0U, &sta)) {
        if (((sta >> 1) & 7U) == 6U) {
            __asm__ volatile("dmb oshst":::"memory");
            *(volatile uint32_t *)(base + 0x0ca4U) = 1U;
            __asm__ volatile("dsb osh":::"memory");
            if (mt6893PmifWaitFsm(base, 0U, &sta)) {
                if (dbgOut) *dbgOut = sta;
                return -2;
            }
        } else {
            if (dbgOut) *dbgOut = sta;
            return -2;
        }
    }
    __asm__ volatile("dmb oshst":::"memory");
    *(volatile uint32_t *)(base + 0x0c84U) = (uint32_t)val & 0xffU;
    *(volatile uint32_t *)(base + 0x0c80U) = (3U << 30) | (1U << 29) | ((slave & 0xfU) << 24) | (addr & 0xffffU);
    __asm__ volatile("dsb osh":::"memory");
    if (mt6893PmifWaitFsm(base, 0U, &sta)) {
        if (dbgOut) *dbgOut = sta;
        return -3;
    }
    if (dbgOut) *dbgOut = sta;
    return 0;
}

static inline uint32_t perfRd32(vm_offset_t base, uint32_t off)
{
    return *(volatile uint32_t *)(base + off);
}



extern "C" void yukino_ui_wifi(const char *line) { (void)line; }
extern "C" void yukino_ui_power(const char *a, const char *b) { (void)a; (void)b; }
extern "C" void chopin_backlight_set(int on);
extern "C" __attribute__((weak)) int chopin_backlight_start(void *) { return -1; }
extern "C" __attribute__((weak)) void chopin_backlight_power(int on) { chopin_backlight_set(on); }
extern "C" __attribute__((weak)) void yukino_mali_set_power(int on) { (void)on; }
extern "C" __attribute__((weak)) void yukino_cpu_dvfs_tick(int display_off, int temp_decic) { (void)display_off; (void)temp_decic; }
extern "C" __attribute__((weak)) void yukino_cpu_boost_hint(void) {}
static volatile int gYukinoDisplayOff = 0;
extern "C" int yukino_display_is_off(void) { return __atomic_load_n(&gYukinoDisplayOff, __ATOMIC_ACQUIRE); }
extern "C" void yukino_ui_crash_ex(const char *name, int pid, int exit_code, int sig, uint64_t exception,
    uint64_t subcode, uint64_t slide, uint64_t mh, uint64_t pc, uint64_t lr, uint64_t far,
    unsigned reason_namespace, uint64_t reason_code, const char *reason_desc, const char *bt_str,
    const char *by_str, int flags)
{
    (void)name; (void)pid; (void)exit_code; (void)sig; (void)exception; (void)subcode;
    (void)slide; (void)mh; (void)pc; (void)lr; (void)far; (void)reason_namespace;
    (void)reason_code; (void)reason_desc; (void)bt_str; (void)by_str; (void)flags;
}
extern "C" void yukino_ui_crash(const char *name,int pid,int sig,uint64_t exception,
    uint64_t subcode,uint64_t slide,uint64_t mh,uint64_t pc,uint64_t lr,uint64_t far,
    unsigned reason_namespace,uint64_t reason_code,const char *reason_desc,const char *bt_str)
{
    yukino_ui_crash_ex(name,pid,0,sig,exception,subcode,slide,mh,pc,lr,far,
        reason_namespace,reason_code,reason_desc,bt_str,NULL,1);
}

enum {
	kYukinoFBGetLayerDefaultSurface  = 3,
	kYukinoFBSwapBegin               = 4,
	kYukinoFBSwapEnd                 = 5,
	kYukinoFBSwapWait                = 6,
	kYukinoFBGetID                   = 7,
	kYukinoFBGetDisplaySize          = 8,
	kYukinoFBRequestPowerChange      = 12,
	kYukinoFBIsMainDisplay           = 18,
	kYukinoFBGetDotPitch             = 28,
	kYukinoFBNotifications           = 72,
};

#define YUKINO_FB_SWAP_REC_SIZE          0x46c
#define YUKINO_FB_LAYERS                 4
#define YUKINO_FB_NOTIFY_TYPES           8
#define YUKINO_FB_NOTIFY_VSYNC           5
#define YUKINO_FB_VSYNC_US               16667

#define YUKINO_FB_FORMAT_BGRA            0x42475241
static uint32_t get32(const uint8_t *,uint32_t);

class IOMobileFramebuffer : public IOService {
	OSDeclareDefaultStructors(IOMobileFramebuffer);
};

OSDefineMetaClassAndStructors(IOMobileFramebuffer, IOService);

class IOMobileFramebufferUserClient;

class AppleCLCD : public IOMobileFramebuffer {
	OSDeclareDefaultStructors(AppleCLCD);

	IOWorkLoop         *fWorkLoop;
	IOTimerEventSource *fVsync;
	uint64_t            fVsyncCount;

	static void vsyncFired(OSObject *owner, IOTimerEventSource *sender);

public:
	uint64_t      fPhys;
	uint32_t      fWidth, fHeight, fRowBytes, fDpi;
	uint32_t      fLogicalW, fLogicalH;
	struct lk_xnu_viewport fViewport;
	uintptr_t     fPixels;          /* kernel mapping of the panel memory */
    IOBufferMemoryDescriptor *fComposition; /* cached, private complete-frame canvas */
	IOMemoryMap  *fMap;
	YukinoSurface *fSurface;         /* cached default drawing surface */
    YukinoSurface *fScanout;         /* private physical output, not the default surface */
	IOLock       *fLock;            /* swaps and client list */
	OSArray      *fClients;
	uint32_t      fSwapID, fCompleted;
	bool          fConsolePaused;
	uint8_t       fPending[YUKINO_FB_SWAP_REC_SIZE];     /* latest swap, not yet shown */
	YukinoSurface *fPendingSurface[YUKINO_FB_LAYERS];
	bool          fDirty;
    bool          fContentDirty;
	bool          fTouchDebug;
	uint32_t      fFlushTicks;    /* vsync ticks between panel copies */
	bool          fPowerOff;      /* RequestPowerChange(0) */
	bool          fBacklightWakePending;
	uint32_t      fWakeSwapID;
	uint64_t      fWakeStartTime;
	uint32_t      fFadeStep;      /* fade-out steps done while off */
	struct FlipPlane { vm_offset_t va; uint32_t layer; uint32_t xOff; };
	uint64_t      fBufPhys[2];
	uintptr_t     fBufPixels[2];
	IOMemoryDescriptor *fBackDesc;
	IOMemoryMap  *fBackMap;
	uint32_t      fFrontIdx;
	vm_offset_t   fDispVa, fDisp1Va;
	FlipPlane     fFlipPlanes[4];
	uint32_t      fFlipPlaneCount, fFlipErr, fFlipTmo, fFlipConsTmo;
	uint32_t      fRecSt, fRecDsi, fRec30, fRec90, fRec130;
	uint64_t      fFlipCount, fLastVsyncSent, fLastSwapTime;
	bool          fFlipInited, fFlipEnabled, fFlipSafeMode, fHasComposed;

	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    void free(void) APPLE_KEXT_OVERRIDE;
	void addClient(IOMobileFramebufferUserClient *client);
	void removeClient(IOMobileFramebufferUserClient *client);
	IOReturn swap(const uint8_t *rec);
	void present(const uint8_t *rec,const YukinoFrameRefs<YukinoSurface,YUKINO_FB_LAYERS> &);
    void complete(uint32_t id);
    void wakeVsync(void) { if (fVsync) fVsync->setTimeoutUS(1000U); }
	bool hasVisiblePixels(uintptr_t pixels, uint32_t *outLit, uint32_t *outPeak) const;
	void maybeFinishWakeBacklight(uintptr_t pixels, uint32_t swapId);
	void earlyDispProtect(void);
	void recoverDisplay(vm_offset_t dscVa, vm_offset_t gpioVa, bool rightOn);
	void initDisplayFlip(void);
	void blitFrame(uintptr_t dst, uintptr_t src);
	void flipWritePlanes(uint64_t phys);
	bool flipFail(uint32_t code, uint64_t a, uint64_t b);
	int flipWaitVblank(uint64_t *dtUsOut);
	uint64_t      fGpuBlitCount;
	uint64_t      fGpuBlitUsSum;
	uint64_t      fLastVblankTime;
	bool flipToBuffer(uint32_t targetIdx, bool skipCpuFlush = false);
	bool touchOverlay(uintptr_t dstPixels, bool forceRedraw);
};

OSDefineMetaClassAndStructors(AppleCLCD, IOMobileFramebuffer);

class IOMobileFramebufferUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IOMobileFramebufferUserClient);

public:
	AppleCLCD          *fFB;
	task_t              fTask;
	mach_port_t         fPort;
	io_user_reference_t fFunc[YUKINO_FB_NOTIFY_TYPES];
	io_user_reference_t fRefcon[YUKINO_FB_NOTIFY_TYPES];

	bool initWithTask(task_t owningTask, void *securityID, UInt32 type) APPLE_KEXT_OVERRIDE;
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	IOReturn registerNotificationPort(mach_port_t port, UInt32 type,
	    io_user_reference_t refCon) APPLE_KEXT_OVERRIDE;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
	    IOExternalMethodDispatch *dispatch, OSObject *target,
	    void *reference) APPLE_KEXT_OVERRIDE;
	void notify(uint32_t type, const uint64_t *values, uint32_t count);
};

OSDefineMetaClassAndStructors(IOMobileFramebufferUserClient, IOUserClient);

bool __attribute__((minsize))
AppleCLCD::start(IOService *provider)
{
	int enabled=0;
	if(!PE_parse_boot_argn("yukino-gui",&enabled,sizeof(enabled)) || enabled!=1 || !IOService::start(provider)) {
		return false;
	}
        struct lk_framebuffer canvas;
        if(yukino_console_framebuffer(&canvas))return false;
        fPhys=canvas.base;fWidth=canvas.width;fHeight=canvas.height;fRowBytes=canvas.stride;
        OSData *dpi=OSDynamicCast(OSData,provider->getProperty("display-dpi"));
        if(!dpi || dpi->getLength()!=4)return false;
        memcpy(&fDpi,dpi->getBytesNoCopy(),4);
        if(!fDpi || fDpi>1000)return false;
        fLogicalW=fWidth;fLogicalH=fHeight;
        OSData *cw=OSDynamicCast(OSData,provider->getProperty("canvas-width"));
        OSData *ch=OSDynamicCast(OSData,provider->getProperty("canvas-height"));
        if(cw && ch && cw->getLength()==4 && ch->getLength()==4){
            memcpy(&fLogicalW,cw->getBytesNoCopy(),4);memcpy(&fLogicalH,ch->getBytesNoCopy(),4);
        }
        if(!fLogicalW || !fLogicalH || fLogicalW>16384 || fLogicalH>16384){fLogicalW=fWidth;fLogicalH=fHeight;}
        int uiFit=1;
        PE_parse_boot_argn("yukino-ui-fit",&uiFit,sizeof(uiFit));
        if((uiFit==1 ? lk_xnu_viewport_panel:lk_xnu_viewport_fill)(fWidth,fHeight,fLogicalW,fLogicalH,&fViewport))
            return false;
        IOLog("YUKINO FB: viewport %ux%u origin=%d,%d policy=%s\n",
              fViewport.width,fViewport.height,fViewport.x,fViewport.y,uiFit==1 ? "full-panel":"aspect-fill");
        if(!uiCrashLock){IOLock *next=IOLockAlloc();
            if(next && !OSCompareAndSwapPtr(NULL,next,&uiCrashLock))IOLockFree(next);}

	int touchDebug=0;
	PE_parse_boot_argn("yukino-touch-debug",&touchDebug,sizeof(touchDebug));
	fTouchDebug=touchDebug==1;
	uint32_t hud=1;
	PE_parse_boot_argn("yukino-cpu-hud",&hud,sizeof(hud));
	cpuHudEnabled=hud!=0;
	uint32_t pprobe=1;
	PE_parse_boot_argn("yukino-perf-probe",&pprobe,sizeof(pprobe));
	perfProbeEnabled=pprobe!=0;
	uint32_t reqOpp=0;
	PE_parse_boot_argn("yukino-a78-opp",&reqOpp,sizeof(reqOpp));
	a78OppReq=reqOpp;
	fLock = IOLockAlloc();
	fClients = OSArray::withCapacity(4);
    fScanout=yukino_surface_create_physical(fPhys,fWidth,fHeight,fRowBytes,YUKINO_FB_FORMAT_BGRA);
    fPixels=fScanout ? fScanout->kernelAddress():0;
    fSurface=yukino_surface_create_buffer(fLogicalW,fLogicalH,(fLogicalW*4+63)&~63U,YUKINO_FB_FORMAT_BGRA);
    fComposition=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,kIODirectionInOut,
        (uint64_t)fRowBytes*fHeight,page_size);
	fWorkLoop = IOWorkLoop::workLoop();
	if (fLock == NULL || fClients == NULL || fPixels == 0 || fSurface == NULL || fWorkLoop == NULL || fComposition == NULL) {
		IOLog("YUKINO FB: setup failed\n");
		OSSafeReleaseNULL(fSurface);
        OSSafeReleaseNULL(fScanout);
		OSSafeReleaseNULL(fWorkLoop);
        OSSafeReleaseNULL(fComposition);
		return false;
	}
	fVsync = IOTimerEventSource::timerEventSource(this, &AppleCLCD::vsyncFired);
	if (fVsync == NULL || fWorkLoop->addEventSource(fVsync) != kIOReturnSuccess) {
		IOLog("YUKINO FB: no vsync timer\n");
		return false;
	}
	uint32_t hz = 10;
	PE_parse_boot_argn("yukino-fb-hz", &hz, sizeof(hz));
	fFlushTicks = (hz == 0 || hz >= 60) ? 1 : 60 / hz;
	fBufPhys[0] = fPhys;
	fBufPixels[0] = fPixels;

	earlyDispProtect();
	fVsync->setTimeoutUS(YUKINO_FB_VSYNC_US);

	setProperty(kIOUserClientClassKey, "IOMobileFramebufferUserClient");
	setProperty("external", false);
	setProperty("YukinoSoftwareVsync",kOSBooleanTrue);
	/* DisplayPipePlaneBaseAlignment omitted: VideoToolbox expects CFDictionary and defaults cleanly to 64 when absent */
	setProperty("DefaultColorSpaceIsSRGB", kOSBooleanTrue);
	registerService();
	(void)chopin_backlight_start(this);
	fBufPhys[0] = fPhys;
	fBufPixels[0] = fPixels;
	IOLog("YUKINO FB: AppleCLCD %ux%u stride %u at 0x%llx, default surface %u, presented as %ux%u\n",
	    fWidth, fHeight, fRowBytes, fPhys, fSurface->id, fLogicalW, fLogicalH);
	return true;
}

static uint32_t gEarlySt, gEarlyS0, gEarlyS1;

static uint64_t __attribute__((minsize, noinline))
flipTicksToUs(uint64_t ticks)
{
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(ticks, &ns);
	return ns / 1000ULL;
}

void __attribute__((minsize)) AppleCLCD::free(void)
{
    if(fVsync){fVsync->cancelTimeout();if(fWorkLoop)fWorkLoop->removeEventSource(fVsync);}
    OSSafeReleaseNULL(fVsync);OSSafeReleaseNULL(fWorkLoop);
    YukinoFrameRefs<YukinoSurface,YUKINO_FB_LAYERS> retired;
    if(fLock)IOLockLock(fLock);
    retired.exchange(fPendingSurface);
    if(fLock)IOLockUnlock(fLock);
    OSSafeReleaseNULL(fClients);OSSafeReleaseNULL(fSurface);OSSafeReleaseNULL(fScanout);OSSafeReleaseNULL(fComposition);
    OSSafeReleaseNULL(fBackMap);OSSafeReleaseNULL(fBackDesc);
    if(fLock){IOLockFree(fLock);fLock=NULL;}
    IOService::free();
}

void __attribute__((minsize))
AppleCLCD::vsyncFired(OSObject *owner, IOTimerEventSource *sender)
{
	AppleCLCD *fb = (AppleCLCD *)owner;
	uint64_t tEnter = mach_absolute_time(), now = tEnter;
	bool sendVsync = !fb->fLastVsyncSent || flipTicksToUs(tEnter - fb->fLastVsyncSent) >= 14500ULL;
	uint64_t count = sendVsync ? ++fb->fVsyncCount : fb->fVsyncCount;
	uint64_t values[6] = {
		(uint32_t)count, (uint32_t)(count >> 32),
		(uint32_t)now, (uint32_t)(now >> 32),
		0, 0,
	};

	IOLockLock(fb->fLock);
	if (fb->fPowerOff) {
		if(fb->fDirty){uint32_t consumed;memcpy(&consumed,fb->fPending+0x50,4);
			if(consumed!=fb->fCompleted){fb->fCompleted=consumed;IOLockWakeup(fb->fLock,&fb->fCompleted,false);}}
		uint32_t step = fb->fFadeStep;
		if (!step) fb->fFadeStep = 7;
		IOLockUnlock(fb->fLock);
		if (!step) {
			uint32_t bi = fb->fFrontIdx ^ 1U;
			uintptr_t dp = (fb->fFlipEnabled && !fb->fFlipSafeMode) ? fb->fBufPixels[bi] : fb->fPixels;
			memset((void *)dp, 0, (size_t)fb->fRowBytes * fb->fHeight);
			if (fb->fFlipEnabled && !fb->fFlipSafeMode) (void)fb->flipToBuffer(bi);
			(void)yukino_console_present();
		}
		if (!usbProbed) (void)fb->touchOverlay(0, false);
		sender->setTimeoutUS(250000U);
		return;
	}
	if (sendVsync) {
		static uint32_t sDvfsTickCnt = 0;
		if (++sDvfsTickCnt >= 60U) { sDvfsTickCnt = 0U; yukino_cpu_dvfs_tick(-1, -1); }
		fb->fLastVsyncSent = tEnter;
		for (unsigned int i = 0; i < fb->fClients->getCount(); i++) {
			IOMobileFramebufferUserClient *client =
			    (IOMobileFramebufferUserClient *)fb->fClients->getObject(i);
			client->notify(YUKINO_FB_NOTIFY_VSYNC, values, 6);
		}
	}
	bool redraw=fb->fContentDirty;
    bool flush=fb->fDirty && (!redraw || (count%fb->fFlushTicks)==0);
        uint8_t rec[YUKINO_FB_SWAP_REC_SIZE];
        YukinoFrameRefs<YukinoSurface,YUKINO_FB_LAYERS> frame;
        if(flush){
            memcpy(rec,fb->fPending,sizeof(rec));
            if(redraw)frame.snapshot(fb->fPendingSurface);
            fb->fDirty=false;fb->fContentDirty=false;
        }
        IOLockUnlock(fb->fLock);
        if(flush){
            if(redraw){yukino_cpu_boost_hint();fb->fLastSwapTime=tEnter;fb->present(rec,frame);}
            else fb->complete(get32(rec,0x50));
        }
        else if(sendVsync && fb->fConsolePaused && (count%fb->fFlushTicks)==0){
            (void)fb->touchOverlay(0, false);
        }

	if (fb->fBacklightWakePending && !fb->fPowerOff) {
		uint64_t wakeUs = flipTicksToUs(tEnter - fb->fWakeStartTime);
		if (wakeUs >= 1200000ULL) {
			bool doFallback = false;
			IOLockLock(fb->fLock);
			if (fb->fBacklightWakePending && !fb->fPowerOff) {
				fb->fBacklightWakePending = false;
				doFallback = true;
			}
			IOLockUnlock(fb->fLock);
			if (doFallback) {
				chopin_backlight_power(1);
				IOLog("YUKINO FB: wake backlight on (+%llums timeout)\n", (unsigned long long)(wakeUs / 1000ULL));
			}
		}
	}
	uint64_t nowEnd = mach_absolute_time();
	uint32_t nextUs = 1000U;
	if (fb->fLastVblankTime > tEnter) {
		nextUs = 200U;
	} else if (fb->fLastVblankTime && nowEnd >= fb->fLastVblankTime) {
		uint64_t rem = YUKINO_FB_VSYNC_US - (flipTicksToUs(nowEnd - fb->fLastVblankTime) % YUKINO_FB_VSYNC_US);
		nextUs = (rem < 1000ULL) ? 1000U : (uint32_t)rem;
		if (fb->fLastSwapTime && flipTicksToUs(nowEnd - fb->fLastSwapTime) < 250000ULL && nextUs > 4000U)
			nextUs = 4000U;
	} else {
		uint32_t elUs = (uint32_t)flipTicksToUs(nowEnd - tEnter);
		nextUs = elUs < YUKINO_FB_VSYNC_US ? (YUKINO_FB_VSYNC_US - elUs) : 1000U;
	}
	sender->setTimeoutUS(nextUs);
}

void __attribute__((minsize))
AppleCLCD::addClient(IOMobileFramebufferUserClient *client)
{
	IOLockLock(fLock);
	fClients->setObject(client);
	IOLockUnlock(fLock);
}

void __attribute__((minsize))
AppleCLCD::removeClient(IOMobileFramebufferUserClient *client)
{
	IOLockLock(fLock);
	unsigned int i = fClients->getNextIndexOfObject(client, 0);
	if (i != (unsigned int)-1) {
		fClients->removeObject(i);
	}
	IOLockUnlock(fLock);
}

static uint32_t
get32(const uint8_t *p, uint32_t off)
{
	uint32_t v;
	memcpy(&v, p + off, 4);
	return v;
}

void AppleCLCD::complete(uint32_t id)
{IOLockLock(fLock);fCompleted=id;IOLockWakeup(fLock,&fCompleted,false);IOLockUnlock(fLock);}

static uint64_t yukino_fb_swap_count;

/*
 * A swap only records the frame: copying 10 MB into the panel on every
 * swap (backboardd presents at 60 Hz) took the whole CPU. The vsync timer
 * shows the latest frame every fFlushTicks ticks (boot-arg yukino-fb-hz,
 * default 10 Hz).
 */
IOReturn __attribute__((minsize))
AppleCLCD::swap(const uint8_t *rec)
{
    YukinoFrameRefs<YukinoSurface,YUKINO_FB_LAYERS> frame;
    /* A transaction is a delta, not a replacement of all four display planes.
     * Upper mask bits carry flags; id0/disable explicitly removes one plane. */
    uint32_t mask=get32(rec,0x104)&((1U<<YUKINO_FB_LAYERS)-1);
    uint32_t disabled=get32(rec,0x108)&mask;
    for(unsigned i=0;i<YUKINO_FB_LAYERS;++i){
        uint32_t id=get32(rec,0x54+4*i);
        if(!(mask&(1U<<i)) || (disabled&(1U<<i)) || !id)continue;
        frame.adopt(i,yukino_surface_copy(id));
        if(!frame[i])return kIOReturnNotFound;
    }
	IOLockLock(fLock);
    for(unsigned i=0;i<YUKINO_FB_LAYERS;++i)
        if(mask&(1U<<i))frame.exchangeSlot(i,fPendingSurface);
    lk_xnu_swap_merge(fPending,rec);
	fDirty = true;
    if(mask)fContentDirty=true;
	IOLockUnlock(fLock);
	uint64_t count=__atomic_add_fetch(&yukino_fb_swap_count,1,__ATOMIC_RELAXED);
    if ((count % 1000) == 0) {
		IOLog("YUKINO FB: %llu swaps\n", count);
	}
    return kIOReturnSuccess;
}


static uint64_t __attribute__((minsize, noinline))
flipRdAddr(vm_offset_t va, uint32_t l)
{
	uint32_t lo = *(volatile uint32_t *)(va + 0x0f40U + 0x20U * l);
	uint32_t hi = *(volatile uint32_t *)(va + 0x0f4cU + 0x20U * l);
	return ((uint64_t)(hi & 0xfU) << 32) | lo;
}

void __attribute__((minsize))
AppleCLCD::blitFrame(uintptr_t dst, uintptr_t src)
{
	uint32_t rb = fRowBytes, bpr = fWidth * 4U;
	for (uint32_t y = 0; y < fHeight; ++y)
		memcpy((void *)(dst + (uint64_t)y * rb), (const void *)(src + (uint64_t)y * rb), bpr);
}

void __attribute__((minsize))
AppleCLCD::flipWritePlanes(uint64_t phys)
{
	for (uint32_t i = 0; i < fFlipPlaneCount; ++i) {
		uint64_t p = phys + fFlipPlanes[i].xOff;
		vm_offset_t va = fFlipPlanes[i].va;
		uint32_t l = fFlipPlanes[i].layer;
		volatile uint32_t *pHi = (volatile uint32_t *)(va + 0x0f4cU + 0x20U * l);
		volatile uint32_t *pLo = (volatile uint32_t *)(va + 0x0f40U + 0x20U * l);
		*pLo = (uint32_t)p;
		*pHi = (*pHi & ~0xfU) | (uint32_t)((p >> 32) & 0xfU);
	}
}

static inline uint32_t
dispRd32(vm_offset_t addr)
{
	return *(volatile uint32_t *)addr;
}

static inline void
dispWr32(vm_offset_t addr, uint32_t val)
{
	*(volatile uint32_t *)addr = val;
}

extern "C" volatile int g_yukino_disp_rec_done = 0;

void __attribute__((minsize, noinline))
AppleCLCD::earlyDispProtect(void)
{
	uint32_t ser = 0;
	if (PE_parse_boot_argn("serial", &ser, sizeof(ser)) ||
	    fWidth != 1080U || fHeight != 2400U || fRowBytes != 4352U || fPhys != 0x78E0C000ULL)
		return;
	if (!fDispVa) fDispVa = ml_io_map(0x14000000ULL, 0x10000ULL);
	if (!fDisp1Va) fDisp1Va = ml_io_map(0x14100000ULL, 0x20000ULL);
	if (!fDispVa) return;
	vm_offset_t dsi = fDispVa + 0xe000U;
	uint32_t dsiMode = dispRd32(dsi + 0x14U);
	uint32_t dsiVact = dispRd32(dsi + 0x2cU);
	if ((dsiMode & 3U) < 1U || dsiVact != fHeight) return;

	uint32_t ovl1Pre = dispRd32(fDispVa + 0x1008U);
	uint32_t pm0Pre = dispRd32(fDispVa + 0xd020U);
	uint32_t pm1Pre = fDisp1Va ? dispRd32(fDisp1Va + 0xd020U) : 0U;

	/* Ensure DISP_POSTMASK0/1 are in RELAY_MODE (BIT0=1) as XNU-stage double insurance */
	if (!(pm0Pre & 1U) || (fDisp1Va && !(pm1Pre & 1U))) {
		uint64_t dt = 0;
		(void)flipWaitVblank(&dt);
		dispWr32(fDispVa + 0xd020U, pm0Pre | 1U);
		dispWr32(fDispVa + 0xd00cU, 0U);
		if (fDisp1Va) {
			dispWr32(fDisp1Va + 0xd020U, pm1Pre | 1U);
			dispWr32(fDisp1Va + 0xd00cU, 0U);
		}
		__asm__ volatile("dsb sy" ::: "memory");
		(void)flipWaitVblank(&dt);
	}
	uint32_t pm0Post = dispRd32(fDispVa + 0xd020U);
	uint32_t pm1Post = fDisp1Va ? dispRd32(fDisp1Va + 0xd020U) : 0U;
	gEarlyS0 = ((pm0Pre & 0xffffU) << 16) | (pm1Pre & 0xffffU);
	gEarlyS1 = ((pm0Post & 0xffffU) << 16) | (pm1Post & 0xffffU);
	gEarlySt = 0xec000000U | ((pm0Post & 0xfU) << 20) | ((pm1Post & 0xfU) << 16) | (ovl1Pre & 0xffffU);
}

void __attribute__((minsize, noinline))
AppleCLCD::recoverDisplay(vm_offset_t dscVa, vm_offset_t gpioVa, bool rightOn)
{
	(void)dscVa; (void)gpioVa; (void)rightOn;
	fRecSt = gEarlySt; fRecDsi = gEarlyS0; fRec30 = gEarlyS1;
}

void __attribute__((minsize))
AppleCLCD::initDisplayFlip(void)
{
	fBufPhys[0] = fPhys;
	fBufPixels[0] = fPixels;
	fFlipPlaneCount = 0;
	fFlipEnabled = false;
	fFlipSafeMode = false;

	fRecSt = 0xeeeeeeeeU;
	fRecDsi = fRec30 = fRec90 = fRec130 = ~0U;
	uint32_t enable = 1, ser = 0;
	PE_parse_boot_argn("yukino-fb-flip", &enable, sizeof(enable));
	if (PE_parse_boot_argn("serial", &ser, sizeof(ser)) ||
	    fWidth != 1080U || fHeight != 2400U || fRowBytes != 4352U || fPhys != 0x78E0C000ULL) {
		__atomic_store_n(&g_yukino_disp_rec_done, 1, __ATOMIC_RELEASE);
		IOLog("YukinoFLIP: skip %ux%u/%u %llx\n", fWidth, fHeight, fRowBytes, fPhys);
		return;
	}
	if (!fDispVa) fDispVa = ml_io_map(0x14000000ULL, 0x10000ULL);
	if (!fDisp1Va) fDisp1Va = ml_io_map(0x14100000ULL, 0x20000ULL);
	vm_offset_t dscVa = ml_io_map(0x14124000ULL, 0x1000ULL);
	vm_offset_t gpioVa = ml_io_map(0x10005000ULL, 0x1000ULL);
	if (!enable || !fDispVa) {
		__atomic_store_n(&g_yukino_disp_rec_done, 1, __ATOMIC_RELEASE);
		IOLog("YukinoFLIP: off %u/%p\n", enable, (void *)fDispVa);
		return;
	}
	{
		uint32_t cg0Pre = fDisp1Va ? dispRd32(fDisp1Va + 0x16100U) : ~0U;
		uint32_t cg1Pre = fDisp1Va ? dispRd32(fDisp1Va + 0x16110U) : ~0U;
		bool rightPre = fDisp1Va && !(cg0Pre & (1U << 21)) && !(cg0Pre & (1U << 18)) && !(cg1Pre & (1U << 8));
		recoverDisplay(dscVa, gpioVa, rightPre);
	}
	__atomic_store_n(&g_yukino_disp_rec_done, 1, __ATOMIC_RELEASE);
	IOLog("YukinoREC: %x %x pw=%x/%x/%x\n", fRecSt, fRecDsi, fRec30, fRec90, fRec130);
	const uint64_t backPhys = 0x78416000ULL;
	const uint64_t frameBytes = (uint64_t)fRowBytes * fHeight;
	const uint64_t pgMask = (uint64_t)page_size - 1ULL;
	const uint64_t backBase = backPhys & ~pgMask;
	const uint64_t backOff = backPhys & pgMask;
	const uint64_t mapLen = ((backOff + frameBytes) + pgMask) & ~pgMask;
	fBackDesc = IOMemoryDescriptor::withPhysicalAddress(backBase, mapLen, kIODirectionInOut);
	fBackMap = fBackDesc ? fBackDesc->map(kIOMapWriteCombineCache) : NULL;
	uintptr_t backVa = fBackMap ? ((uintptr_t)fBackMap->getVirtualAddress() + (uintptr_t)backOff) : 0;
	if (!backVa) {
		IOLog("YukinoFLIP: map %p/%p\n", fBackDesc, fBackMap);
		return;
	}

	uint32_t cg0 = fDisp1Va ? *(volatile uint32_t *)(fDisp1Va + 0x16100U) : ~0U;
	uint32_t cg1 = fDisp1Va ? *(volatile uint32_t *)(fDisp1Va + 0x16110U) : ~0U;
	bool rightOn = fDisp1Va && !(cg0 & (1U << 21)) && !(cg0 & (1U << 18)) && !(cg1 & (1U << 8));

	uint32_t dsiCon = *(volatile uint32_t *)(fDispVa + 0xe010U);
	uint32_t dsiMode = *(volatile uint32_t *)(fDispVa + 0xe014U);
	uint32_t dsiVact = *(volatile uint32_t *)(fDispVa + 0xe02cU);
	uint32_t coveredW = 0, dupCount = 0;
	vm_offset_t dupVa[2] = {0, 0};
	bool backConflict = false;
	for (uint32_t eng = 0; eng < (rightOn ? 6U : 3U); ++eng) {
		vm_offset_t ovlVa = (eng < 3U ? fDispVa : fDisp1Va) + (eng % 3U) * 0x1000U;
		uint32_t en = *(volatile uint32_t *)(ovlVa + 0x000cU);
		uint32_t sc = *(volatile uint32_t *)(ovlVa + 0x002cU);
		if (!(en & 1U) || en == ~0U || sc == ~0U)
			continue;
		for (uint32_t l = 0; l < 4U; ++l) {
			if (!(sc & (1U << l)))
				continue;
			uint32_t sz = *(volatile uint32_t *)(ovlVa + 0x0038U + 0x20U * l);
			uint32_t ph = *(volatile uint32_t *)(ovlVa + 0x0040U + 0x20U * l);
			uint32_t pl = *(volatile uint32_t *)(ovlVa + 0x0044U + 0x20U * l);
			uint64_t addr = flipRdAddr(ovlVa, l);
			uint32_t w = sz & 0xffffU, h = sz >> 16;
			uint32_t pitch = ((ph & 0xfU) << 16) | (pl & 0xffffU);
			IOLog("YukinoFLIP: e%u.%u %llx %ux%u/%u\n", eng, l, addr, w, h, pitch);
			if (h == fHeight && w > 0U && w <= fWidth && pitch == fRowBytes &&
			    addr >= fPhys && addr < fPhys + (uint64_t)fWidth * 4U) {
				uint32_t xOff = (uint32_t)(addr - fPhys);
				if (xOff + w * 4U <= fWidth * 4U && fFlipPlaneCount < 4U) {
					fFlipPlanes[fFlipPlaneCount++] = { ovlVa, l, xOff };
					coveredW += w;
				}
			} else if ((eng == 0U || eng == 3U) && l == 1U &&
			    addr >= backPhys && addr < backPhys + frameBytes && dupCount < 2U) {
				dupVa[dupCount++] = ovlVa;
			} else if (addr >= backPhys && addr < backPhys + frameBytes) {
				backConflict = true;
			}
		}
	}
	bool dsiOk = (dsiCon == 0x01000000U || (dsiCon & 2U) != 0U) &&
	    dsiCon != ~0U && (dsiMode & 3U) >= 1U && dsiVact == fHeight;
	if (!dsiOk || fFlipPlaneCount == 0 || coveredW < fWidth || backConflict) {
		IOLog("YukinoFLIP: dis %x/%x/%u n=%u w=%u cf=%u\n",
		    dsiCon, dsiMode, dsiVact, fFlipPlaneCount, coveredW, backConflict ? 1U : 0U);
		return;
	}
	if (dupCount) {
		uint64_t dt = 0;
		if (flipWaitVblank(&dt) != 0) {
			IOLog("YukinoFLIP: prep vbl err\n");
			return;
		}
		for (uint32_t i = 0; i < dupCount; ++i) {
			vm_offset_t dva = dupVa[i];
			*(volatile uint32_t *)(dva + 0x002cU) &= ~2U;
			*(volatile uint32_t *)(dva + 0x00e0U) &= ~1U;
			uint32_t uf = *(volatile uint32_t *)(dva + 8U) & ((1U << 2) | (0xfU << 9));
			if (uf) *(volatile uint32_t *)(dva + 8U) = ~uf;
		}
		for (uint32_t i = 0; i < fFlipPlaneCount; ++i) {
			uint32_t uf = *(volatile uint32_t *)(fFlipPlanes[i].va + 8U) & ((1U << 2) | (0xfU << 9));
			if (uf) *(volatile uint32_t *)(fFlipPlanes[i].va + 8U) = ~uf;
		}
		__asm__ volatile("dsb sy" ::: "memory");
		if (flipWaitVblank(&dt) != 0) {
			IOLog("YukinoFLIP: prep vbl err\n");
			return;
		}
		for (uint32_t i = 0; i < dupCount; ++i) {
			if (*(volatile uint32_t *)(dupVa[i] + 0x002cU) & 2U) {
				IOLog("YukinoFLIP: prep stk\n");
				return;
			}
		}
		IOLog("YukinoFLIP: prep ok d=%u\n", dupCount);
	}
	fBufPhys[1] = backPhys;
	fBufPixels[1] = backVa;
	fFlipEnabled = true;
	IOLog("YukinoFLIP: on n=%u w=%u f0=%llx f1=%llx %x/%x\n",
	    fFlipPlaneCount, coveredW, fBufPhys[0], fBufPhys[1], dsiCon, dsiMode);
}

bool __attribute__((minsize, noinline))
AppleCLCD::flipFail(uint32_t code, uint64_t a, uint64_t b)
{
	++fFlipErr;
	fFlipSafeMode = true;
	IOLog("YukinoFLIP: err%u %llx/%llx\n", code, a, b);
	return false;
}

int __attribute__((minsize, noinline))
AppleCLCD::flipWaitVblank(uint64_t *dtUsOut)
{
	volatile uint32_t *dsiIntSta = (volatile uint32_t *)(fDispVa + 0xe00cU);
	for (uint32_t tries = 0; tries < 2U && (*dsiIntSta & (1U << 4)); ++tries) {
		*dsiIntSta = ~(1U << 4);
		__asm__ volatile("dsb sy" ::: "memory");
	}
	if (*dsiIntSta & (1U << 4))
		return -1;

	if (fLastVblankTime) {
		uint64_t since = flipTicksToUs(mach_absolute_time() - fLastVblankTime);
		if (since < 14000ULL)
			IOSleep((uint32_t)((14000ULL - since) / 1000ULL));
	}
	uint64_t tStart = mach_absolute_time(), tPrev = tStart;
	for (;;) {
		uint32_t st = *dsiIntSta;
		uint64_t tNow = mach_absolute_time();
		if (st & (1U << 4)) {
			uint64_t dtUs = flipTicksToUs(tNow - tPrev);
			if (dtUs <= 250ULL) {
				fLastVblankTime = tNow;
				if (dtUsOut) *dtUsOut = dtUs;
				return 0;
			}
			*dsiIntSta = ~(1U << 4);
			__asm__ volatile("dsb sy" ::: "memory");
			tNow = mach_absolute_time();
		}
		if (flipTicksToUs(tNow - tStart) >= 40000ULL)
			return 1;
		tPrev = tNow;
		IODelay(25);
	}
}

bool __attribute__((minsize))
AppleCLCD::flipToBuffer(uint32_t targetIdx, bool skipCpuFlush)
{
	if (!fFlipEnabled || fFlipSafeMode || targetIdx > 1U || targetIdx == fFrontIdx ||
	    !fDispVa || !fFlipPlaneCount)
		return false;

	if (!skipCpuFlush) {
		const uintptr_t va = fBufPixels[targetIdx];
		const uint64_t frameBytes = (uint64_t)fRowBytes * fHeight;
		for (uint64_t off = 0; off < frameBytes; off += 64ULL) {
			__asm__ volatile("dc cvac, %0" :: "r"(va + off) : "memory");
		}
	}
	__asm__ volatile("dsb sy" ::: "memory");

	const uint64_t frontPhys = fBufPhys[fFrontIdx];
	const uint64_t targetPhys = fBufPhys[targetIdx];
	for (uint32_t i = 0; i < fFlipPlaneCount; ++i) {
		vm_offset_t vaP = fFlipPlanes[i].va;
		uint32_t l = fFlipPlanes[i].layer;
		uint32_t sc = *(volatile uint32_t *)(vaP + 0x002cU);
		uint64_t cur = flipRdAddr(vaP, l);
		uint64_t want = frontPhys + fFlipPlanes[i].xOff;
		if (!(sc & (1U << l)) || cur != want)
			return flipFail(1U, cur, want);
	}

	uint64_t dtUs = 0;
	int vw = flipWaitVblank(&dtUs);
	if (vw < 0)
		return flipFail(2U, *(volatile uint32_t *)(fDispVa + 0xe00cU), 0ULL);
	if (vw > 0) {
		++fFlipTmo;
		if (++fFlipConsTmo >= 5U)
			return flipFail(3U, *(volatile uint32_t *)(fDispVa + 0xe00cU), fFlipTmo);
		return false;
	}
	fFlipConsTmo = 0;

	flipWritePlanes(targetPhys);
	__asm__ volatile("dsb sy" ::: "memory");

	for (uint32_t i = 0; i < fFlipPlaneCount; ++i) {
		uint64_t rbAddr = flipRdAddr(fFlipPlanes[i].va, fFlipPlanes[i].layer);
		uint64_t want = targetPhys + fFlipPlanes[i].xOff;
		if (rbAddr != want) {
			flipWritePlanes(frontPhys);
			__asm__ volatile("dsb sy" ::: "memory");
			return flipFail(4U, rbAddr, want);
		}
	}

	fFrontIdx = targetIdx;
	fPixels = fBufPixels[targetIdx];
	uint64_t fc = ++fFlipCount;
	if (fc == 1ULL || fc == 10ULL || fc == 100ULL || (fc % 250ULL) == 0ULL) {
		IOLog("YukinoFLIP: #%llu %llx dt=%llu err=%u/%u\n",
		    fc, targetPhys, dtUs, fFlipErr, fFlipTmo);
	}
	return true;
}

extern "C" int yukino_gpu_blit_fb(uint64_t dst_phys, uint32_t dst_w, uint32_t dst_h, uint32_t dst_bpr,
                                   uintptr_t src_va, uint32_t src_alloc_sz, uint32_t src_bpr,
                                   uint32_t sx0, uint32_t sy0, uint32_t step_x, uint32_t step_y,
                                   uint32_t src_id, uint32_t *out_gpu_us, uint32_t *out_dc_us, int is_xr10);
extern "C" uint32_t yukino_gpu_blit_fail_count(void);

static __attribute__((noinline, minsize)) enum lk_pixel_format
yukino_fb_surf_info(const YukinoSurface *s, uint32_t *out_off, uint32_t *out_bpr, int *out_xr10)
{
    uint32_t pf = s->pixelFormat, off = s->offset, bpr = s->bytesPerRow;
    int xr10 = 0;
    if (pf == 0x62336138U) {
        if (s->planeCount > 2U) return (enum lk_pixel_format)0;
        if (s->planeCount >= 2U) {
            const struct yukino_surface_plane *p0 = &s->planes[0];
            if (p0->bytesPerElement != 4U || p0->elementWidth != 1U || p0->elementHeight != 1U)
                return (enum lk_pixel_format)0;
            off = s->offset + p0->offset;
            bpr = p0->bytesPerRow ? p0->bytesPerRow : s->bytesPerRow;
        } else if (s->bytesPerElement != 4U || s->elementWidth != 1U || s->elementHeight != 1U) {
            return (enum lk_pixel_format)0;
        }
        if (!bpr) bpr = (s->width * 4U + 63U) & ~63U;
        xr10 = 1;
    } else {
        if (s->planeCount || s->bytesPerElement != 4U || s->elementWidth != 1U || s->elementHeight != 1U)
            return (enum lk_pixel_format)0;
        if (pf == 0x77333072U) {
            if (!bpr) bpr = (s->width * 4U + 63U) & ~63U;
            xr10 = 1;
        } else if (pf != 0x42475241U && pf != 0x52474241U) {
            return (enum lk_pixel_format)0;
        }
    }
    if (off >= s->allocSize || !bpr) return (enum lk_pixel_format)0;
    *out_off = off; *out_bpr = bpr; *out_xr10 = xr10;
    return (pf == 0x52474241U) ? LK_PIXEL_ABGR8888 : LK_PIXEL_ARGB8888;
}

void __attribute__((minsize))
AppleCLCD::present(const uint8_t *rec,const YukinoFrameRefs<YukinoSurface,YUKINO_FB_LAYERS> &frame)
{
        uint32_t mask=get32(rec,0x104)&((1U<<YUKINO_FB_LAYERS)-1);int changed=0;
        /* Phase 3A-2: Hardware Mali-G77 Compute Shader fast path for fullscreen single BGRA layer */
        if (fFlipEnabled && !fFlipSafeMode && !yukino_console_present()) {
            uint32_t activeCount = 0, onlyLayer = 0;
            YukinoSurface *onlySurf = nullptr;
            for (uint32_t layer = 0; layer < YUKINO_FB_LAYERS; ++layer) {
                uint32_t id = get32(rec, 0x54 + 4 * layer);
                if (!(mask & (1U << layer)) || !id) continue;
                YukinoSurface *s = frame[layer];
                if (!s) continue;
                ++activeCount;
                onlyLayer = layer;
                onlySurf = s;
            }
            if (activeCount == 1U && onlySurf) {
                uintptr_t address = onlySurf->kernelAddress();
                uint32_t sOff = 0, sBpr = 0; int isXr10 = 0;
                if (address && yukino_fb_surf_info(onlySurf, &sOff, &sBpr, &isXr10) == LK_PIXEL_ARGB8888 &&
                    (sBpr & 3U) == 0U) {
                    const uint8_t *a = rec + 0x64 + 16 * onlyLayer;
                    const uint8_t *b = rec + 0xc4 + 16 * onlyLayer;
                    int sx = (int32_t)get32(a, 0), sy = (int32_t)get32(a, 4);
                    int dx = (int32_t)get32(b, 0), dy = (int32_t)get32(b, 4);
                    int sw = (int32_t)get32(a, 8), sh = (int32_t)get32(a, 12);
                    int width = (int32_t)get32(b, 8), height = (int32_t)get32(b, 12);
                    if (sw <= 0 || sh <= 0) { sw = (int)onlySurf->width; sh = (int)onlySurf->height; }
                    if (width <= 0 || height <= 0) { width = (int)onlySurf->width; height = (int)onlySurf->height; }
                    int pdx = fViewport.x + (int)(((int64_t)dx * (int64_t)fViewport.width) / (int64_t)fLogicalW);
                    int pdx2 = fViewport.x + (int)(((int64_t)(dx + width) * (int64_t)fViewport.width) / (int64_t)fLogicalW);
                    int pdy = fViewport.y + (int)(((int64_t)dy * (int64_t)fViewport.height) / (int64_t)fLogicalH);
                    int pdy2 = fViewport.y + (int)(((int64_t)(dy + height) * (int64_t)fViewport.height) / (int64_t)fLogicalH);
                    dx = pdx; dy = pdy; width = pdx2 - pdx; height = pdy2 - pdy;
                    if (dx <= 0 && dy <= 0 && dx + width >= (int)fWidth &&
                        dy + height >= (int)fHeight && sw > 0 && sh > 0) {
                        uint32_t stepX = (uint32_t)(((uint64_t)(uint32_t)sw << 16) / (uint64_t)(uint32_t)width);
                        uint32_t stepY = (uint32_t)(((uint64_t)(uint32_t)sh << 16) / (uint64_t)(uint32_t)height);
                        int sx0i = sx + (int)(((int64_t)(-dx) * (int64_t)sw) / (int64_t)width);
                        int sy0i = sy + (int)(((int64_t)(-dy) * (int64_t)sh) / (int64_t)height);
                        if (sx0i >= 0 && sy0i >= 0) {
                            uint32_t bi = fFrontIdx ^ 1U;
                            uint32_t gpuUs = 0, dcUs = 0;
                            if (yukino_gpu_blit_fb(fBufPhys[bi], fWidth, fHeight, fRowBytes,
                                                   address + sOff,
                                                   (uint32_t)(onlySurf->allocSize - sOff),
                                                   sBpr,
                                                   (uint32_t)sx0i, (uint32_t)sy0i,
                                                   stepX, stepY, onlySurf->id, &gpuUs, &dcUs, isXr10) == 0) {
                                yukino_console_set_graphics(1);
                                fHasComposed = true;
                                complete(get32(rec, 0x50));
                                (void)touchOverlay(fBufPixels[bi], true);
                                if (flipToBuffer(bi, true)) {
                                    uint64_t gc = ++fGpuBlitCount;
                                    fGpuBlitUsSum += gpuUs;
                                    if (gc <= 3ULL || (gc % 250ULL) == 0ULL) {
                                        IOLog("YukinoGPUBLIT: #%llu avg_us=%u last_us=%u dc_us=%u fb=%llu fail=%u pf=0x%x bpr=%u xr=%d\n",
                                              gc, (uint32_t)(fGpuBlitUsSum / gc), gpuUs, dcUs,
                                              (unsigned long long)bi, yukino_gpu_blit_fail_count(),
                                              onlySurf->pixelFormat, sBpr, isXr10);
                                    }
                                    if (!fConsolePaused) {
                                        fConsolePaused = true;
                                        IOLog("YukinoXNU: first iOS display frame presented\n");
                                    }
                                    maybeFinishWakeBacklight(fBufPixels[bi], get32(rec, 0x50));
                                    return;
                                }
                            }
                        }
                    }
                }
            }
        }
        uintptr_t staging=(uintptr_t)fComposition->getBytesNoCopy();
        struct lk_framebuffer dst={staging,(uint64_t)fRowBytes*fHeight,fWidth,fHeight,fRowBytes,LK_PIXEL_XRGB8888};
        /* Compose against black, never the previous scanout. Removed/moving
         * layers must not leave stale pixels, and blending must not read WC RAM.
         * The cached default surface remains an independent input here. */
        memset((void *)staging,0,dst.size);
        for(uint32_t layer=0;layer<YUKINO_FB_LAYERS;++layer){
            uint32_t id=get32(rec,0x54+4*layer);
            if(!(mask&(1U<<layer)) || !id)continue;
            YukinoSurface *surface=frame[layer];
            if(!surface)continue;
            uintptr_t address=surface->kernelAddress();
            uint32_t sOff=0,sBpr=0; int isXr10=0;
            enum lk_pixel_format format=yukino_fb_surf_info(surface,&sOff,&sBpr,&isXr10);
            if(address && format){
                struct lk_framebuffer src={address+sOff,surface->allocSize-sOff,
                    surface->width,surface->height,sBpr,format};
                const uint8_t *a=rec+0x64+16*layer,*b=rec+0xc4+16*layer;
                int sx=(int32_t)get32(a,0),sy=(int32_t)get32(a,4),dx=(int32_t)get32(b,0),dy=(int32_t)get32(b,4);
                int sw=(int32_t)get32(a,8),sh=(int32_t)get32(a,12);
                int width=(int32_t)get32(b,8),height=(int32_t)get32(b,12);
                if(sw<=0 || sh<=0){sw=(int)surface->width;sh=(int)surface->height;}
                if(width<=0 || height<=0){width=(int)surface->width;height=(int)surface->height;}
                int pdx = fViewport.x + (int)(((int64_t)dx * (int64_t)fViewport.width) / (int64_t)fLogicalW);
                int pdx2 = fViewport.x + (int)(((int64_t)(dx + width) * (int64_t)fViewport.width) / (int64_t)fLogicalW);
                int pdy = fViewport.y + (int)(((int64_t)dy * (int64_t)fViewport.height) / (int64_t)fLogicalH);
                int pdy2 = fViewport.y + (int)(((int64_t)(dy + height) * (int64_t)fViewport.height) / (int64_t)fLogicalH);
                dx = pdx; dy = pdy; width = pdx2 - pdx; height = pdy2 - pdy;
                int copied=isXr10 ? lk_fb_blit_xr10_scaled(&dst,&src,sx,sy,sw,sh,dx,dy,width,height) : lk_fb_blit_scaled(&dst,&src,sx,sy,sw,sh,dx,dy,width,height,changed);
                if(copied>0)changed=1;
            }
        }
        /* Publish once after composition. Even an empty/clipped frame clears
         * the old image. Copy only visible bytes, retaining scanout padding. */
        yukino_console_set_graphics(1);
        fHasComposed = true;
        if (fFlipEnabled && !fFlipSafeMode) {
            uint32_t bi = fFrontIdx ^ 1U;
            uintptr_t dstPixels = fBufPixels[bi];
            blitFrame(dstPixels, (uintptr_t)staging);
            (void)touchOverlay(dstPixels, true);
            if (!flipToBuffer(bi)) {
                blitFrame(fPixels, (uintptr_t)staging);
                (void)touchOverlay(fPixels, true);
            }
        } else {
            blitFrame(fPixels, (uintptr_t)staging);
            (void)touchOverlay(fPixels, true);
        }
        if(yukino_console_present()){
            IOLockLock(fLock);fDirty=true;fContentDirty=true;IOLockUnlock(fLock);return;
        }
        if(!fConsolePaused){fConsolePaused=true;IOLog("YukinoXNU: first iOS display frame presented\n");}
        /* Consuming a fully clipped/empty transaction still completes its
         * fence. Visibility is independent of resource lifetime/completion. */
        maybeFinishWakeBacklight((fFlipEnabled && !fFlipSafeMode) ? fBufPixels[fFrontIdx] : fPixels, get32(rec, 0x50));
        complete(get32(rec,0x50));
}

bool __attribute__((minsize))
AppleCLCD::hasVisiblePixels(uintptr_t pixels, uint32_t *outLit, uint32_t *outPeak) const
{
	if (outLit) *outLit = 0;
	if (outPeak) *outPeak = 0;
	if (!pixels || !fWidth || !fHeight || !fRowBytes)
		return true;
	uint32_t lit = 0, peak = 0;
	for (uint32_t gy = 1; gy <= 8; ++gy) {
		uint32_t y = (uint32_t)(((uint64_t)fHeight * gy) / 9ULL);
		uintptr_t rowAddr = pixels + (uintptr_t)y * fRowBytes;
		for (uint32_t gx = 1; gx <= 8; ++gx) {
			uint32_t x = (uint32_t)(((uint64_t)fWidth * gx) / 9ULL);
			uintptr_t pAddr = rowAddr + (uintptr_t)x * 4U;
			__asm__ volatile("dc civac, %0" :: "r"(pAddr) : "memory");
		}
	}
	__asm__ volatile("dsb sy" ::: "memory");
	for (uint32_t gy = 1; gy <= 8; ++gy) {
		uint32_t y = (uint32_t)(((uint64_t)fHeight * gy) / 9ULL);
		const volatile uint32_t *row = (const volatile uint32_t *)(pixels + (uintptr_t)y * fRowBytes);
		for (uint32_t gx = 1; gx <= 8; ++gx) {
			uint32_t x = (uint32_t)(((uint64_t)fWidth * gx) / 9ULL);
			uint32_t px = row[x];
			uint32_t r = (px >> 16) & 0xFFU;
			uint32_t g = (px >> 8) & 0xFFU;
			uint32_t b = px & 0xFFU;
			uint32_t ch = (r > g) ? ((r > b) ? r : b) : ((g > b) ? g : b);
			if (ch > peak) peak = ch;
			if (ch >= 40U) ++lit;
		}
	}
	if (outLit) *outLit = lit;
	if (outPeak) *outPeak = peak;
	return (lit >= 4U) || (peak >= 80U);
}

void __attribute__((minsize))
AppleCLCD::maybeFinishWakeBacklight(uintptr_t pixels, uint32_t swapId)
{
	if (!fBacklightWakePending || fPowerOff)
		return;
	if (swapId <= fWakeSwapID)
		return;
	uint32_t lit = 0, peak = 0;
	if (!hasVisiblePixels(pixels, &lit, &peak))
		return;
	bool doOn = false;
	uint64_t startTicks = 0;
	IOLockLock(fLock);
	if (fBacklightWakePending && !fPowerOff) {
		fBacklightWakePending = false;
		startTicks = fWakeStartTime;
		doOn = true;
	}
	IOLockUnlock(fLock);
	if (doOn) {
		chopin_backlight_power(1);
		uint64_t ms = flipTicksToUs(mach_absolute_time() - startTicks) / 1000ULL;
		IOLog("YUKINO FB: wake backlight on (+%llums, swap=%u, lit=%u, peak=%u)\n",
		      (unsigned long long)ms, swapId, lit, peak);
	}
}

/* Debug-only, native framebuffer workloop owns these writes. No MMIO, HID
 * lock or SPI transaction runs here. Reuse XNU's existing 8x16 vc font.
 * Redraw after compositing so the evidence survives the Hello screen. */
bool __attribute__((minsize)) AppleCLCD::touchOverlay(uintptr_t dstPixels, bool forceRedraw)
{
    if(fWidth<64 || fHeight<96 || !fPixels)return false;
    uintptr_t hudPixels = dstPixels;
    bool hudRetry = forceRedraw || cpuHudRetry;
    const uint32_t bg=0xff000000U;
    bool changed=false;
    uint32_t total=0,online=0,mask=0,failMask=0,tmoMask=0;
    int32_t lastErr=0;
    yukino_cpu_debug_status(&total,&online,&mask,&failMask,&tmoMask,&lastErr);
    if(!usbProbed && total>0 && online==total){
        usbProbed=true;
        mt6893ProbeUsb0();
        pearl_usb_probe();
    }
    if(usbProbed && !fFlipInited){
        fFlipInited=true;
        initDisplayFlip();
    }
    if(perfProbeEnabled && !perfProbed && total>0 && online==total){
        perfProbed=true;
        perfApmixedVa=ml_io_map(0x1000c000ULL,0x4000ULL);
        perfMcucfgVa=ml_io_map(0x0c538000ULL,0x4000ULL);
        perfPmifVa=ml_io_map(0x10027000ULL,0x1000ULL);
        if(!pmicProbed){
            pmicProbed=true;
            /* Read MT6359P ldo_vsram_proc1 via serialized PWRAP (0x10026000 SWINF_2) */
            int rc0=yukino_pwrap_read16(0x0008U,&vsramHwcid);
            int rc1=yukino_pwrap_read16(0x000AU,&vsramSwcid);
            int rc2=yukino_pwrap_read16(0x1b44U,&vsramRgRaw);
            int rc3=yukino_pwrap_read16(0x1e88U,&vsramCon0);
            int rc4=yukino_pwrap_read16(0x1e8cU,&vsramMon);
            int rc5=yukino_pwrap_read16(0x1e90U,&vsramVosel1);
            int rc6=yukino_pwrap_read16(0x1ea2U,&vsramTrack0);
            vsramRc=(rc0|rc1|rc2|rc3|rc4|rc5|rc6);
            if(vsramRc==0 && (vsramHwcid==0U || vsramHwcid==0xffffU))vsramRc=-7;

            if(perfPmifVa){
                pmicV1Rc=mt6893PmifRead8(perfPmifVa,6U,0x1499U,&pmicV1Sel,&pmicV1Dbg);
                if(pmicV1Rc==0){uint32_t d=0; if(mt6893PmifRead8(perfPmifVa,6U,0x149dU,&pmicV1En,&d)!=0)pmicV1En=0xffU;}
                pmicV2Rc=mt6893PmifRead8(perfPmifVa,7U,0x1599U,&pmicV2Sel,&pmicV2Dbg);
                if(pmicV2Rc==0){uint32_t d=0; if(mt6893PmifRead8(perfPmifVa,7U,0x159dU,&pmicV2En,&d)!=0)pmicV2En=0xffU;}

            }
            /* Boot-arg gated A78 safe DVFS (chopin FY_26G26G table):
             * =1: OPP11 1162MHz @ 750.0mV (posdiv /2)
             * =2: OPP9  1451MHz @ 812.5mV (posdiv /2)
             * =3: OPP3  2200MHz @ 968.75mV (posdiv /1, Vs=1068.75mV)
             * =4: OPP4  1985MHz @ 918.75mV (posdiv /1, Vs=1018.75mV) */
            struct A78OppCfg { uint32_t mhz; uint8_t vprocSel; uint32_t vsramUv; uint32_t posdivSel; };
            static A78OppCfg kA78Opps[4] = {
                { 1162U, 0x78U,  850000U, 1U },
                { 1451U, 0x82U,  912500U, 1U },
                { 2200U, 0x9bU, 1068750U, 0U },
                { 1985U, 0x93U, 1018750U, 0U },
            };
            if(a78OppReq>=1U && a78OppReq<=4U && perfPmifVa && perfApmixedVa && perfMcucfgVa &&
               pmicV1Rc==0 && vsramRc==0 && (pmicV1En&1U)!=0 && (vsramMon&1U)!=0){
                const A78OppCfg &cfg = kA78Opps[a78OppReq - 1U];
                uint32_t curVprocUv=(uint32_t)pmicV1Sel*6250U;
                uint32_t vselDa=(vsramVosel1>>8)&0x7fU;
                uint32_t curVsramUv=500000U+vselDa*6250U;
                uint32_t tgtMHz=cfg.mhz;
                uint8_t tgtVprocSel=cfg.vprocSel;
                uint32_t tgtVprocUv=(uint32_t)tgtVprocSel*6250U;
                uint32_t tgtVsramUv=cfg.vsramUv;
                uint32_t tgtPosdiv=cfg.posdivSel;
                uint8_t tgtVsramSel=(uint8_t)((tgtVsramUv-500000U)/6250U);
                static uint32_t divOffs[4]={0x22a4U,0x22a8U,0x22acU,0x22b0U};
                static uint32_t conOffs[4]={0x22cU,0x23cU,0x24cU,0x21cU};
                bool srcOk=true;
                for(int k=0;k<4;++k){
                    if(((perfRd32(perfMcucfgVa,divOffs[k])>>9)&3U)!=1U)srcOk=false;
                }
                if(!srcOk || curVprocUv<600000U || curVprocUv>1100000U ||
                   curVsramUv<750000U || curVsramUv>1150000U || curVsramUv<curVprocUv){
                    a78OppStatus=-1;
                }else if((vsramTrack0&1U)!=0U){
                    /* Hardware tracking active: refuse unverified blind write */
                    a78OppStatus=-2;
                }else if(tgtVprocUv>curVprocUv){
                    bool voltOk=true;
                    uint32_t stepVproc=curVprocUv, stepVsram=curVsramUv;
                    for(int step=0;step<8 && (stepVproc<tgtVprocUv || stepVsram<tgtVsramUv);++step){
                        /* Stage 1: Raise vsram_proc1 (0x1b44) first and confirm 0x1e90 before raising V1 */
                        uint32_t nextVsram=tgtVsramUv;
                        if(nextVsram > stepVproc + 200000U)nextVsram=stepVproc + 200000U; /* keep <= 200mV above stepVproc */
                        if(nextVsram < 850000U)nextVsram=850000U;
                        if(nextVsram > 1120000U)nextVsram=1120000U;
                        if(nextVsram > stepVsram){
                            uint8_t sSel=(uint8_t)((nextVsram-500000U+6249U)/6250U);
                            if(sSel>tgtVsramSel)sSel=tgtVsramSel;
                            uint16_t curElr=0;
                            if(yukino_pwrap_read16(0x1b44U,&curElr)!=0 ||
                               yukino_pwrap_write16(0x1b44U,(uint16_t)((curElr & ~0x7fU) | (sSel & 0x7fU)))!=0){
                                a78OppStatus=-7;voltOk=false;break;
                            }
                            uint32_t sTargetUv=500000U+(uint32_t)sSel*6250U;
                            bool sAck=false;
                            uint16_t rbVs=0;
                            for(int poll=0;poll<25;++poll){
                                IODelay(100);
                                if(yukino_pwrap_read16(0x1e90U,&rbVs)==0){
                                    uint32_t rbUv=500000U+((rbVs>>8)&0x7fU)*6250U;
                                    if(rbUv>=sTargetUv && rbUv<=1120000U && (rbUv-stepVproc)<=250000U){
                                        stepVsram=rbUv;
                                        vsramVosel1=rbVs;
                                        sAck=true;
                                        break;
                                    }
                                }
                            }
                            if(!sAck){a78OppStatus=-3;voltOk=false;break;}
                        }
                        /* Stage 2: Raise V1 (MT6315@6 0x1449) and confirm 0x1499 before next step / PLL raise */
                        uint32_t nextVproc=tgtVprocUv;
                        if(stepVsram > 100000U){
                            uint32_t cap=stepVsram - 100000U;
                            if(nextVproc > cap)nextVproc=cap;
                        }
                        if(nextVproc > stepVproc){
                            uint8_t pSel=(uint8_t)((nextVproc+6249U)/6250U);
                            if(pSel>tgtVprocSel)pSel=tgtVprocSel;
                            uint32_t wd=0;
                            if(mt6893PmifWrite8(perfPmifVa,6U,0x1449U,pSel,&wd)!=0){
                                a78OppStatus=-8;voltOk=false;break;
                            }
                            uint32_t pTargetUv=(uint32_t)pSel*6250U;
                            bool pAck=false;
                            uint8_t rbV1=0; uint32_t rbDbg=0;
                            for(int poll=0;poll<25;++poll){
                                IODelay(100);
                                if(mt6893PmifRead8(perfPmifVa,6U,0x1499U,&rbV1,&rbDbg)==0){
                                    uint32_t rbUv=(uint32_t)rbV1*6250U;
                                    if(rbUv>=pTargetUv && stepVsram>=rbUv+75000U){
                                        stepVproc=rbUv;
                                        pmicV1Sel=rbV1;
                                        pAck=true;
                                        break;
                                    }
                                }
                            }
                            if(!pAck){a78OppStatus=-4;voltOk=false;break;}
                        }
                    }
                    uint8_t rbV1=0; uint32_t rbDbg=0; uint16_t rbVs=0;
                    if(!voltOk){
                        /* a78OppStatus already recorded (-3/-4/-7/-8) */
                    }else if(mt6893PmifRead8(perfPmifVa,6U,0x1499U,&rbV1,&rbDbg)!=0 ||
                             yukino_pwrap_read16(0x1e90U,&rbVs)!=0){
                        a78OppStatus=-9;
                    }else{
                        uint32_t rbVprocUv=(uint32_t)rbV1*6250U;
                        uint32_t rbVsramUv=500000U+((rbVs>>8)&0x7fU)*6250U;
                        if(rbVprocUv<tgtVprocUv || rbVsramUv<tgtVsramUv || rbVsramUv<rbVprocUv+75000U || rbVsramUv-rbVprocUv>250000U){
                            a78OppStatus=-4;
                        }else{
                            pmicV1Sel=rbV1;
                            vsramVosel1=rbVs;
                            uint32_t vcoMHz = tgtMHz << tgtPosdiv;
                            uint32_t dds=((vcoMHz<<14)+25U)/26U;
                            /* 1) Update DDS across all 4 L cores while posdiv stays >= current (/4), wait 30us */
                            for(int k=0;k<4;++k){
                                uint32_t c1=perfRd32(perfApmixedVa,conOffs[k]);
                                c1=(c1 & ~0x3fffffU) | (dds & 0x3fffffU) | (1U<<31);
                                __asm__ volatile("dmb oshst":::"memory");
                                *(volatile uint32_t *)(perfApmixedVa+conOffs[k])=c1;
                                __asm__ volatile("dsb osh":::"memory");
                            }
                            IODelay(30);
                            /* 2) Ensure ckdiv1=8 (/1) across all 4 L cores */
                            for(int k=0;k<4;++k){
                                uint32_t d1=perfRd32(perfMcucfgVa,divOffs[k]);
                                if(((d1>>17)&0x1fU)!=8U){
                                    d1=(d1 & ~(0x1fU<<17)) | (8U<<17);
                                    __asm__ volatile("dmb oshst":::"memory");
                                    *(volatile uint32_t *)(perfMcucfgVa+divOffs[k])=d1;
                                    __asm__ volatile("dsb osh":::"memory");
                                }
                            }
                            /* 3) Switch posdiv -> tgtPosdiv (0=/1 or 1=/2) across all 4 L cores, wait 5us */
                            for(int k=0;k<4;++k){
                                uint32_t c1=perfRd32(perfApmixedVa,conOffs[k]);
                                if(((c1>>24)&7U)!=tgtPosdiv){
                                    c1=(c1 & ~(7U<<24)) | ((tgtPosdiv&7U)<<24);
                                    __asm__ volatile("dmb oshst":::"memory");
                                    *(volatile uint32_t *)(perfApmixedVa+conOffs[k])=c1;
                                    __asm__ volatile("dsb osh":::"memory");
                                }
                            }
                            IODelay(5);
                            a78OppStatus=1;
                        }
                    }
                    IOLog("YukinoOPP req=%u status=%d V1=%02x Vs=%04x L0=%08x/%08x\n",
                        a78OppReq,a78OppStatus,pmicV1Sel,vsramVosel1,
                        perfRd32(perfApmixedVa,0x22cU),perfRd32(perfMcucfgVa,0x22a4U));
                }else{
                    a78OppStatus=-5;
                }
            }else if(a78OppReq!=0U){
                a78OppStatus=-6;
            }
        }

    }
    (void)hudPixels; (void)hudRetry; (void)bg; (void)cpuHudEnabled; (void)cpuHudRetry;
    return changed;
#if 0
    bool overlay=false;
    if(uiCrashLock && fWidth>=64 && fHeight>=160){
        char lines[4][112];unsigned count;
        if(count){
            unsigned columns=(fWidth-32)/16;
            for(unsigned line=0;line<4;++line){
                size_t length=strlen(lines[line]);
                for(unsigned gy=0;gy<32;++gy){
                    volatile uint32_t *row=(volatile uint32_t *)(fPixels+(uint64_t)(fHeight-160+line*32+gy)*fRowBytes);
                    for(unsigned col=0;col<columns;++col){
                        unsigned ch=col<length ? (unsigned char)lines[line][col]:' ';
                        unsigned bits=iso_font[ch*16+gy/2];
                        for(unsigned gx=0;gx<16;++gx)row[16+col*16+gx]=(bits&(1U<<(gx/2))) ? 0x00ffffff:0;
                    }
                }
            }
            overlay=true;
        }
    }
    if(overlay || fWidth<64 || fHeight<96)return overlay;
    char text[4][128]={{0}};
    bool power=false;unsigned lineCount=2;
    if(uiCrashLock){
        IOLockLock(uiCrashLock);power=powerText[0][0]!=0 || powerText[2][0]!=0;
        if(power){
            lineCount=powerText[2][0] && fHeight>=128 ? 3:2;
            if(powerText[3][0] && fHeight>=160)lineCount=4;
            for(unsigned i=0;i<lineCount;++i)strlcpy(text[i],powerText[i],sizeof(text[i]));
        }
        IOLockUnlock(uiCrashLock);
    }
    if(!power){
        if(!fTouchDebug)return false;
        struct lk_touch_diagnostics d;yukino_touch_diagnostics(&d);
        lk_u32 clients,events;yukino_hid_touch_diagnostics(&clients,&events);
        snprintf(text[0],sizeof(text[0]),"TOUCH ready=%d irq=%u poll=%u rx=%u ok=%u err=%u",d.ready,d.irq,d.polls,d.packets,d.frames,d.rejected);
        snprintf(text[1],sizeof(text[1]),"f=%02x p=%02x xy=%u,%u req=%u st=%d HID=%u/%u",d.flags,d.point,d.x,d.y,d.request,d.status,clients,events);
    }
    unsigned columns=(fWidth-32)/16;
    for(unsigned line=0;line<lineCount;++line){
        size_t length=strlen(text[line]);
        for(unsigned gy=0;gy<32;++gy){
            volatile uint32_t *row=(volatile uint32_t *)(fPixels+(uint64_t)(fHeight-32*(lineCount+1)+line*32+gy)*fRowBytes);
            for(unsigned col=0;col<columns;++col){
                unsigned ch=col<length ? (unsigned char)text[line][col]:' ';
                unsigned bits=iso_font[ch*16+gy/2];
                for(unsigned gx=0;gx<16;++gx)row[16+col*16+gx]=(bits&(1U<<(gx/2))) ? 0x00ffffff:0;
            }
        }
    }
    return true;
#endif
}

bool __attribute__((minsize))
IOMobileFramebufferUserClient::initWithTask(task_t owningTask, void *securityID, UInt32 type)
{
	if (type || !owningTask || !IOUserClient::initWithTask(owningTask, securityID, type)) {
		return false;
	}
	fTask = owningTask;
	return true;
}

bool __attribute__((minsize))
IOMobileFramebufferUserClient::start(IOService *provider)
{
	fFB = OSDynamicCast(AppleCLCD, provider);
	if (fFB == NULL || !IOUserClient::start(provider)) {
		return false;
	}
	fFB->addClient(this);
	return true;
}

IOReturn __attribute__((minsize))
IOMobileFramebufferUserClient::clientClose(void)
{
	if (fFB != NULL) {
		fFB->removeClient(this);
		IOLockLock(fFB->fLock);
		mach_port_t old = fPort;
		fPort = MACH_PORT_NULL;
		IOLockUnlock(fFB->fLock);
		if (old != MACH_PORT_NULL) {
			releaseNotificationPort(old);
		}
	}
	terminate();
	return kIOReturnSuccess;
}

IOReturn __attribute__((minsize))
IOMobileFramebufferUserClient::registerNotificationPort(mach_port_t port, __unused UInt32 type,
    __unused io_user_reference_t refCon)
{
	mach_port_t old;
	IOLockLock(fFB->fLock);
	old = fPort;
	fPort = port;
	IOLockUnlock(fFB->fLock);
	if (old != MACH_PORT_NULL) {
		releaseNotificationPort(old);
	}
	return kIOReturnSuccess;
}

/* Called with the framebuffer lock held. */
void __attribute__((minsize))
IOMobileFramebufferUserClient::notify(uint32_t type, const uint64_t *values, uint32_t count)
{
	OSAsyncReference64 ref;

	if (type >= YUKINO_FB_NOTIFY_TYPES || fFunc[type] == 0 || fPort == MACH_PORT_NULL) {
		return;
	}
	bzero(ref, sizeof(ref));
	setAsyncReference64(ref, fPort, (mach_vm_address_t)fFunc[type], fRefcon[type], fTask);
	sendAsyncResult64WithOptions(ref, kIOReturnSuccess, (io_user_reference_t *)values, count,
	    kIOUserNotifyOptionCanDrop);
}


IOReturn __attribute__((minsize))
IOMobileFramebufferUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args,
    __unused IOExternalMethodDispatch *dispatch, __unused OSObject *target,
    __unused void *reference)
{
        if(!args || args->asyncWakePort || args->scalarInputCount>8 || args->scalarOutputCount>8 ||
           (args->scalarInputCount && !args->scalarInput) || (args->scalarOutputCount && !args->scalarOutput) ||
           args->structureInputSize>4096 || args->structureOutputSize>4096 || args->structureOutputDescriptor)
            return kIOReturnBadArgument;
        IOReturn ret = kIOReturnSuccess;
	uint64_t out[2] = { 0, 0 };
	uint32_t outCount = 0;

	switch (selector) {
	case kYukinoFBGetLayerDefaultSurface:
		out[0] = yukino_surface_port_in_task(fFB->fSurface, fTask);
		outCount = 1;
		break;
	case kYukinoFBSwapBegin:
		IOLockLock(fFB->fLock);
		out[0] = ++fFB->fSwapID;
		IOLockUnlock(fFB->fLock);
		outCount = 1;
		break;
	case kYukinoFBSwapEnd: {
		uint8_t rec[YUKINO_FB_SWAP_REC_SIZE];
		if (args->structureInputDescriptor != NULL ||
		    !args->structureInput || args->structureInputSize != YUKINO_FB_SWAP_REC_SIZE) {
			ret = kIOReturnBadArgument;
			break;
		}
		memcpy(rec, args->structureInput, sizeof(rec));
		ret=fFB->swap(rec);
		break;
	}
	case kYukinoFBGetID:
		out[0] = 0;
		outCount = 1;
		break;
	case kYukinoFBGetDisplaySize:
		out[0] = fFB->fLogicalW;
		out[1] = fFB->fLogicalH;
		outCount = 2;
		break;
	case kYukinoFBIsMainDisplay:
		out[0] = 1;
		outCount = 1;
		break;
	case kYukinoFBGetDotPitch:
		out[0] = fFB->fDpi;
		outCount = 1;
		break;
	case kYukinoFBNotifications:
		if (args->scalarInputCount >= 3 && args->scalarInput[2] < YUKINO_FB_NOTIFY_TYPES) {
			uint32_t type = (uint32_t)args->scalarInput[2];
			IOLockLock(fFB->fLock);
			fFunc[type] = args->scalarInput[0];
			fRefcon[type] = args->scalarInput[1];
			IOLockUnlock(fFB->fLock);
			char name[32];
			proc_selfname(name, sizeof(name));
			IOLog("YUKINO FB: %s notifications type %u %s\n", name, type,
			    args->scalarInput[0] ? "on" : "off");
		}
		break;
	case kYukinoFBRequestPowerChange:
		if (args->scalarInputCount >= 1) {
			bool off = args->scalarInput[0] == 0;
			bool doBlOff = false;
			bool doBlOnNow = false;
			IOLockLock(fFB->fLock);
			if (off != fFB->fPowerOff) {
				fFB->fPowerOff = off;
				fFB->fFadeStep = 0;
				fFB->fDirty = true;     /* on: redraw the latest frame */
                fFB->fContentDirty=true;
				if (off) {
					fFB->fBacklightWakePending = false;
					doBlOff = true;
				} else {
					fFB->fBacklightWakePending = true;
					fFB->fWakeSwapID = fFB->fSwapID;
					fFB->fWakeStartTime = mach_absolute_time();
				}
			} else if (off) {
				fFB->fBacklightWakePending = false;
				doBlOff = true;
			} else if (!fFB->fBacklightWakePending) {
				doBlOnNow = true;
			}
			IOLockUnlock(fFB->fLock);
			__atomic_store_n(&gYukinoDisplayOff, off ? 1 : 0, __ATOMIC_RELEASE);
			if (doBlOff) {
				chopin_backlight_power(0);
				yukino_mali_set_power(0);
				yukino_cpu_dvfs_tick(1, -1);
			} else {
				yukino_cpu_boost_hint();
				yukino_cpu_dvfs_tick(0, -1);
				yukino_mali_set_power(1);
				fFB->wakeVsync();
				if (doBlOnNow)
					chopin_backlight_power(1);
			}
			IOLog("YUKINO FB: display %s%s\n", off ? "off" : "on", (!off && !doBlOnNow) ? " (backlight deferred)" : "");
		}
		break;
        case kYukinoFBSwapWait:
            if(args->scalarInputCount){
                uint64_t requested=args->scalarInput[0],deadline;
                clock_interval_to_deadline(500,kMillisecondScale,&deadline);
                IOLockLock(fFB->fLock);
                if(requested>fFB->fSwapID){IOLockUnlock(fFB->fLock);return kIOReturnBadArgument;}
                while(requested>fFB->fCompleted){
                    int result=IOLockSleepDeadline(fFB->fLock,&fFB->fCompleted,deadline,THREAD_INTERRUPTIBLE);
                    if(result!=THREAD_AWAKENED){IOLockUnlock(fFB->fLock);return kIOReturnTimeout;}
                }
                IOLockUnlock(fFB->fLock);
            }
            break;
        default:
            ret=kIOReturnUnsupported;
            break;
	}

	if(args->scalarOutputCount<outCount)return kIOReturnNoSpace;
	for (uint32_t i = 0; i < args->scalarOutputCount; i++) {
		args->scalarOutput[i] = i < outCount ? out[i] : 0;
	}
	args->scalarOutputCount=outCount;
	if (args->structureOutputDescriptor == NULL && args->structureOutput != NULL) {
		bzero(args->structureOutput, args->structureOutputSize);
	}
	return ret;
}
#endif /* YUKINO */
