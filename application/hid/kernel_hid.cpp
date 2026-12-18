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

 * Adapted from ios-sweet 45263bee51df HID glue; no SoC registers.
 */
/*
 * YukinoXNU: HID event services for the iOS userland (backboardd's HID event
 * system).
 *
 * backboardd watches for IOService objects with HIDServiceSupport = true,
 * opens them with IOServiceOpen type 'esuc' (IOHIDEventServiceUserClient,
 * compiled here from IOHIDFamily-1915.140.3, the version the iOS 16.7
 * userland ships) and reads serialized IOHIDEvents from the user client's
 * shared queue. This file has the minimal IOHIDEventService base class and
 * two services:
 *
 *   YukinoHIDButtons  consumer-control keys (power, volume, home)
 *   YukinoHIDTouch    the built-in touch screen (digitizer collections)
 *
 * Hardware drivers feed them through the C entry points yukino_hid_key()
 * and yukino_hid_touch(). Boot-arg yukino-hid-test=N (seconds) presses Home
 * every N seconds, to test the event path without input hardware.
 */
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <IOKit/IOService.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOTimerEventSource.h>
#include <libkern/c++/OSArray.h>
#include <pexpert/pexpert.h>
extern "C" {
#include <lk/xnu_console.h>
#include <lk/xnu_touch.h>
extern "C" __attribute__((weak)) int yukino_display_is_off(void) { return 0; }
extern "C" __attribute__((weak)) void yukino_cpu_boost_hint(void) {}
#include <lk/xnu_viewport.h>
void yukino_touch_set_fw_reg(uint64_t phys, uint64_t size);
#include <lk/xnu_buttons.h>
#include <lk/buttons.h>
#include <pexpert/device_tree.h>
}

#include "IOHIDEventService.h"
#include "IOHIDEventServiceUserClient.h"
#include "IOHIDEvent.h"
#include "IOHIDKeys.h"
#include "IOHIDPrivateKeys.h"
#include "IOHIDUsageTables.h"

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

extern "C" uint64_t mach_absolute_time(void);

/* One open client: the user client and its event callback. */
class IOHIDEventServiceClient : public OSObject {
	OSDeclareDefaultStructors(IOHIDEventServiceClient);
public:
	bool                       initClient() { return OSObject::init(); }
	IOService                 *client;
	void                      *context;
	IOHIDEventService::Action  action;
};
OSDefineMetaClassAndStructors(IOHIDEventServiceClient, OSObject);

#define super IOService
OSDefineMetaClassAndStructors(IOHIDEventService, IOService);

bool
IOHIDEventService::start(IOService *provider)
{
	int enabled=0;
	if(!PE_parse_boot_argn("yukino-gui",&enabled,sizeof(enabled)) || enabled!=1 || !super::start(provider)) {
		return false;
	}
	_clientLock = IOLockAlloc();
	_clients = OSArray::withCapacity(2);
	_hidWorkLoop = getWorkLoop();
	if (!_clientLock || !_clients || !_hidWorkLoop) {
		return false;
	}
	_hidWorkLoop->retain();
	_hidGate = IOCommandGate::commandGate(this);
	if (!_hidGate || _hidWorkLoop->addEventSource(_hidGate) != kIOReturnSuccess) {
		return false;
	}

	OSString *transport = getTransport();
	OSString *product = getProduct();
	setProperty(kIOHIDTransportKey, transport);
	setProperty(kIOHIDProductKey, product);
	setProperty(kIOHIDManufacturerKey, "Yukino");
	setProperty(kIOHIDVendorIDKey, getVendorID(), 32);
	setProperty(kIOHIDProductIDKey, getProductID(), 32);
	setProperty(kIOHIDLocationIDKey, (unsigned long long)getProductID(), 32);
	setProperty(kIOHIDReportIntervalKey, getReportInterval(), 32);
	setProperty(kIOHIDPrimaryUsagePageKey, getPrimaryUsagePage(), 32);
	setProperty(kIOHIDPrimaryUsageKey, getPrimaryUsage(), 32);
	setProperty(kIOHIDBuiltInKey, kOSBooleanTrue);
	setProperty("YukinoInputBackend","event bridge; physical driver pending");
	OSSafeReleaseNULL(transport);
	OSSafeReleaseNULL(product);

	OSDictionary *pair = OSDictionary::withCapacity(2);
	OSArray *pairs = OSArray::withCapacity(1);
	OSNumber *page = OSNumber::withNumber(getPrimaryUsagePage(), 32);
	OSNumber *usage = OSNumber::withNumber(getPrimaryUsage(), 32);
	if (pair && pairs && page && usage) {
		pair->setObject(kIOHIDDeviceUsagePageKey, page);
		pair->setObject(kIOHIDDeviceUsageKey, usage);
		pairs->setObject(pair);
		setProperty(kIOHIDDeviceUsagePairsKey, pairs);
	}
	OSSafeReleaseNULL(pair);
	OSSafeReleaseNULL(pairs);
	OSSafeReleaseNULL(page);
	OSSafeReleaseNULL(usage);

	/* What IOHIDFamily's "IOHIDEventServiceUserClient" personality merges in. */
	setProperty("HIDServiceSupport", kOSBooleanTrue);
	setProperty("IOUserClientClass", "IOHIDEventServiceUserClient");
	return true;
}

void
IOHIDEventService::free(void)
{
	if (_hidGate && _hidWorkLoop) {
		_hidWorkLoop->removeEventSource(_hidGate);
	}
	OSSafeReleaseNULL(_hidGate);
	OSSafeReleaseNULL(_hidWorkLoop);
	OSSafeReleaseNULL(_clients);
	if (_clientLock) {
		IOLockFree(_clientLock);
		_clientLock = NULL;
	}
	super::free();
}

bool
IOHIDEventService::open(IOService *client, IOOptionBits options, void *context, Action action)
{
	IOHIDEventServiceClient *data = OSTypeAlloc(IOHIDEventServiceClient);
	bool ok = false;

	if (data && data->initClient()) {
		data->client = client;
		data->context = context;
		data->action = action;
		ok = super::open(client, options, data);
	}
	OSSafeReleaseNULL(data);
	IOLog("YukinoXNU HID: %s open by %s -> %d\n", getName(), client ? client->getName() : "?", ok);
	return ok;
}

void
IOHIDEventService::close(IOService *forClient, IOOptionBits options)
{
	super::close(forClient, options);
}

bool
IOHIDEventService::handleOpen(IOService *client, IOOptionBits options __unused, void *argument)
{
	IOHIDEventServiceClient *data = OSDynamicCast(IOHIDEventServiceClient, (OSObject *)argument);
	bool ok = false;

	if (!data) {
		return false;
	}
	IOLockLock(_clientLock);
	if (!handleIsOpenLocked(client)) {
		/* Copy on write: dispatchEvent iterates a snapshot without the lock. */
		OSArray *next = OSArray::withArray(_clients, _clients->getCount() + 1);
		if (next && next->setObject(data)) {
			_clients->release();
			_clients = next;
			ok = true;
		} else {
			OSSafeReleaseNULL(next);
		}
	}
	IOLockUnlock(_clientLock);
	return ok;
}

void
IOHIDEventService::handleClose(IOService *client, IOOptionBits options __unused)
{
	IOLockLock(_clientLock);
	OSArray *next = OSArray::withCapacity(_clients->getCount());
	if (next) {
		for (unsigned int i = 0; i < _clients->getCount(); i++) {
			IOHIDEventServiceClient *data = (IOHIDEventServiceClient *)_clients->getObject(i);
			if (data->client != client) {
				next->setObject(data);
			}
		}
		_clients->release();
		_clients = next;
	}
	IOLockUnlock(_clientLock);
}

bool
IOHIDEventService::handleIsOpenLocked(const IOService *client) const
{
	for (unsigned int i = 0; i < _clients->getCount(); i++) {
		IOHIDEventServiceClient *data = (IOHIDEventServiceClient *)_clients->getObject(i);
		if (client == NULL || data->client == client) {
			return true;
		}
	}
	return false;
}

bool
IOHIDEventService::handleIsOpen(const IOService *client) const
{
	IOLockLock(_clientLock);
	bool open = handleIsOpenLocked(client);
	IOLockUnlock(_clientLock);
	return open;
}

void
IOHIDEventService::dispatchEvent(IOHIDEvent *event, IOOptionBits options)
{
	OSArray *clients;

	event->setSenderID(getRegistryEntryID());
	IOLockLock(_clientLock);
	clients = _clients;
	clients->retain();
	IOLockUnlock(_clientLock);

	for (unsigned int i = 0; i < clients->getCount(); i++) {
		IOHIDEventServiceClient *data = (IOHIDEventServiceClient *)clients->getObject(i);
		if (data->action) {
			(*data->action)(data->client, this, data->context, event, options);
		}
	}
	clients->release();
}

IOHIDEvent *
IOHIDEventService::copyEvent(IOHIDEventType type __unused, IOHIDEvent *matching __unused, IOOptionBits options __unused)
{
	return NULL;
}

IOHIDEvent *
IOHIDEventService::copyMatchingEvent(OSDictionary *matching __unused)
{
	return NULL;
}

IOReturn
IOHIDEventService::setElementValue(UInt32 usagePage __unused, UInt32 usage __unused, UInt32 value __unused)
{
	return kIOReturnUnsupported;
}

IOReturn
IOHIDEventService::setProperties(OSObject *properties)
{
	/* The event system pushes its settings here; nothing to configure. */
	return OSDynamicCast(OSDictionary, properties) ? kIOReturnSuccess : kIOReturnBadArgument;
}

UInt32
IOHIDEventService::getPrimaryUsagePage()
{
	return 0;
}

UInt32
IOHIDEventService::getPrimaryUsage()
{
	return 0;
}

OSString *
IOHIDEventService::getTransport()
{
	return OSString::withCString("Virtual");
}

OSString *
IOHIDEventService::getProduct()
{
	return OSString::withCString(getName());
}

UInt32
IOHIDEventService::getVendorID()
{
	return 0;
}

UInt32
IOHIDEventService::getProductID()
{
	return 0;
}

UInt32
IOHIDEventService::getReportInterval()
{
	return 10000;	/* us */
}

IOReturn
IOHIDEventService::newUserClient(task_t owningTask, void *securityID, UInt32 type,
    OSDictionary *properties, IOUserClient **handler)
{
	IOUserClient *client;

	if (type != kIOHIDEventServiceUserClientType) {
		IOLog("YukinoXNU HID: %s user client type 0x%x unsupported\n", getName(), (unsigned)type);
		return super::newUserClient(owningTask, securityID, type, properties, handler);
	}
	client = OSTypeAlloc(IOHIDEventServiceUserClient);
	if (!client) {
		return kIOReturnNoMemory;
	}
	if (!client->initWithTask(owningTask, securityID, type)) {
		client->release();
		IOLog("YukinoXNU HID: %s user client init refused\n", getName());
		return kIOReturnBadArgument;
	}
	if (!client->attach(this)) {
		client->release();
		return kIOReturnUnsupported;
	}
	if (!client->start(this)) {
		client->detach(this);
		client->release();
		return kIOReturnUnsupported;
	}
	*handler = client;
	return kIOReturnSuccess;
}

/*
 * Buttons. iOS takes the side/volume/home buttons as consumer-control
 * keyboard events (AppleM68Buttons publishes the same usage pair).
 */
class YukinoHIDButtons : public IOHIDEventService {
	OSDeclareDefaultStructors(YukinoHIDButtons);
public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void free(void) APPLE_KEXT_OVERRIDE;
	void key(UInt32 usage, bool down);
protected:
	virtual UInt32 getPrimaryUsagePage() APPLE_KEXT_OVERRIDE { return kHIDPage_Consumer; }
	virtual UInt32 getPrimaryUsage() APPLE_KEXT_OVERRIDE { return kHIDUsage_Csmr_ConsumerControl; }
	virtual UInt32 getProductID() APPLE_KEXT_OVERRIDE { return 1; }
private:
	static void pollFired(OSObject *, IOTimerEventSource *);
	IOTimerEventSource *fPoll;
	struct lk_buttons fButtons;
	int fHardware;
};
OSDefineMetaClassAndStructors(YukinoHIDButtons, IOHIDEventService);

/*
 * Touch screen: digitizer collection events with finger children,
 * coordinates normalized to 0..1 like IOHIDEventDriver produces for
 * absolute digitizers.
 */
#define YUKINO_TOUCH_FINGERS 10
class YukinoHIDTouch : public IOHIDEventService {
	OSDeclareDefaultStructors(YukinoHIDTouch);
public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void touch(int finger, bool down, int x, int y);
	void frame(const struct lk_touch_frame &,UInt32,UInt32);
	void diagnostics(lk_u32 *clients,lk_u32 *events);
	void free(void) APPLE_KEXT_OVERRIDE;
	static void pollFired(OSObject *,IOTimerEventSource *);
protected:
	virtual UInt32 getPrimaryUsagePage() APPLE_KEXT_OVERRIDE { return kHIDPage_Digitizer; }
	virtual UInt32 getPrimaryUsage() APPLE_KEXT_OVERRIDE { return kHIDUsage_Dig_TouchScreen; }
	virtual UInt32 getProductID() APPLE_KEXT_OVERRIDE { return 2; }
private:
	IOLock *fLock;
	bool fDown[YUKINO_TOUCH_FINGERS];
	bool fEdge[YUKINO_TOUCH_FINGERS];
	IOTimerEventSource *fPoll;
	int fHardware;
	unsigned fErrors;
	bool fFirstFrame;
    bool fQemuTest;
	lk_u32 fSent;
	IOFixed fX[YUKINO_TOUCH_FINGERS];
	IOFixed fY[YUKINO_TOUCH_FINGERS];
	lk_u32 fCanvasW, fCanvasH;
	bool fFullCanvas;
};
OSDefineMetaClassAndStructors(YukinoHIDTouch, IOHIDEventService);

static YukinoHIDButtons *gYukinoButtons;
static YukinoHIDTouch *gYukinoTouch;
/* Local debugger fixture only: magic, seq, kind, x/key, y, down, ack, status.
 * Never polled on a physical phone, even if its boot arguments are mistaken. */
extern "C" { volatile uint32_t yukino_qemu_input[8]; }
extern "C" void yukino_hid_key(int,int);

bool
YukinoHIDButtons::start(IOService *provider)
{
	if (!IOHIDEventService::start(provider)) {
		return false;
	}
	/* Periodic 8s Menu/Home test timer disabled so navigation in apps is never interrupted. */
    fPoll=IOTimerEventSource::timerEventSource(this,&YukinoHIDButtons::pollFired);
    if(!fPoll || _hidWorkLoop->addEventSource(fPoll)!=kIOReturnSuccess)return false;
    fPoll->setTimeoutMS(1);
	gYukinoButtons = this;
	registerService();
	IOLog("YukinoXNU HID: buttons registered (test timer disabled)\n");
	return true;
}

void
YukinoHIDButtons::key(UInt32 usage, bool down)
{
	IOHIDEvent *event = IOHIDEvent::keyboardEvent(mach_absolute_time(), kHIDPage_Consumer, usage, down);

	if (event) {
		dispatchEvent(event);
		event->release();
	}
}

void YukinoHIDButtons::free(void)
{
    if(gYukinoButtons==this)gYukinoButtons=NULL;
    if(fPoll){fPoll->cancelTimeout();if(_hidWorkLoop)_hidWorkLoop->removeEventSource(fPoll);}
    OSSafeReleaseNULL(fPoll);
    IOHIDEventService::free();
}

void YukinoHIDButtons::pollFired(OSObject *owner,IOTimerEventSource *sender)
{
    YukinoHIDButtons *self=(YukinoHIDButtons *)owner;
    if(!self->fHardware){
        self->fHardware=yukino_buttons_open();
        if(self->fHardware!=1)return;
        self->setProperty("YukinoInputBackend","corot keypad / MT6363");
        IOLog("YukinoXNU HID: physical button backend ready\n");
    }
    unsigned pressed=0;
    int error=yukino_buttons_sample(&pressed);
    uint64_t now;clock_get_uptime(&now);
    uint64_t ns;absolutetime_to_nanoseconds(now,&ns);
    unsigned changed=lk_buttons_update(&self->fButtons,error ? ~0U:pressed,ns/1000000,30);
    static const UInt32 usage[]={kHIDUsage_Csmr_Power,kHIDUsage_Csmr_VolumeIncrement,kHIDUsage_Csmr_VolumeDecrement};
    for(unsigned i=0;i<3;++i)
        if(changed&(1U<<i))self->key(usage[i],(self->fButtons.stable&(1U<<i))!=0);
    if(error){IOLog("YukinoXNU HID: button transport stopped; held keys released\n");return;}
    sender->setTimeoutMS(10);
}


bool
YukinoHIDTouch::start(IOService *provider)
{
	fLock = IOLockAlloc();
	if (!fLock || !IOHIDEventService::start(provider)) {
		return false;
	}
	/* The digitizer covers the main display (backboardd maps it 1:1). */
	setProperty("DisplayIntegrated", kOSBooleanTrue);
	struct lk_framebuffer fb;
	uint32_t dpi=0;
	if(!yukino_console_framebuffer(&fb)){
		int uiFit=1;
		PE_parse_boot_argn("yukino-ui-fit",&uiFit,sizeof(uiFit));
		fFullCanvas=(uiFit==1);
		fCanvasW=fb.width; fCanvasH=fb.height;
		IORegistryEntry *disp=IORegistryEntry::fromPath("/arm-io/disp0",gIODTPlane);
		if(disp){
			OSData *cw=OSDynamicCast(OSData,disp->getProperty("canvas-width"));
			OSData *ch=OSDynamicCast(OSData,disp->getProperty("canvas-height"));
			OSData *dp=OSDynamicCast(OSData,disp->getProperty("display-dpi"));
			if(cw && cw->getLength()==4) memcpy(&fCanvasW,cw->getBytesNoCopy(),4);
			if(ch && ch->getLength()==4) memcpy(&fCanvasH,ch->getBytesNoCopy(),4);
			if(dp && dp->getLength()==4) memcpy(&dpi,dp->getBytesNoCopy(),4);
			disp->release();
		}
		if(dpi && dpi<=1000){
			setProperty("SurfaceWidth",(unsigned long long)((uint64_t)fCanvasW*254*65536/(dpi*10)),32);
			setProperty("SurfaceHeight",(unsigned long long)((uint64_t)fCanvasH*254*65536/(dpi*10)),32);
		}
	}
	gYukinoTouch = this;
    int test=0;DTEntry testNode;const void *compat;unsigned compatSize;
    const char ramDisplay[]="yukino,ram-framebuffer";
    if(PE_parse_boot_argn("yukino-qemu-input",&test,sizeof(test)) && test==1 &&
       SecureDTLookupEntry(NULL,"/yukino-framebuffer",&testNode)==kSuccess &&
       SecureDTGetProperty(testNode,"compatible",&compat,&compatSize)==kSuccess &&
       compatSize==sizeof(ramDisplay) && !memcmp(compat,ramDisplay,sizeof(ramDisplay))){
        fQemuTest=true;
        __atomic_store_n(&yukino_qemu_input[0],0x5951494eU,__ATOMIC_RELEASE);
        setProperty("YukinoInputBackend","QEMU debugger fixture");
        IOLog("YukinoXNU HID: QEMU input fixture ready\n");
    }
	registerService();
	fPoll=IOTimerEventSource::timerEventSource(this,&YukinoHIDTouch::pollFired);
	if(fPoll && _hidWorkLoop->addEventSource(fPoll)==kIOReturnSuccess)fPoll->setTimeoutMS(100);
	else OSSafeReleaseNULL(fPoll);
	IOLog("YukinoXNU HID: touch registered\n");
	return true;
}

void
YukinoHIDTouch::free(void)
{
    if(gYukinoTouch==this)gYukinoTouch=NULL;
    if(fPoll){fPoll->cancelTimeout();if(_hidWorkLoop)_hidWorkLoop->removeEventSource(fPoll);}
    OSSafeReleaseNULL(fPoll);
    if(fLock){IOLockFree(fLock);fLock=NULL;}
    IOHIDEventService::free();
}

static void touch_delay(unsigned ms){IOSleep(ms);}
void YukinoHIDTouch::pollFired(OSObject *owner,IOTimerEventSource *sender)
{
    YukinoHIDTouch *self=(YukinoHIDTouch *)owner;
    if(self->fQemuTest){
        uint32_t seq=__atomic_load_n(&yukino_qemu_input[1],__ATOMIC_ACQUIRE);
        if(seq!=__atomic_load_n(&yukino_qemu_input[6],__ATOMIC_RELAXED)){
            uint32_t kind=yukino_qemu_input[2],x=yukino_qemu_input[3],y=yukino_qemu_input[4];
            uint32_t down=yukino_qemu_input[5],status=1;
            struct lk_framebuffer fb;
            if(down<=1 && kind==1 && !yukino_console_framebuffer(&fb) && x<fb.width && y<fb.height){
                self->touch(0,down!=0,(int)x,(int)y);status=0;
            }else if(down<=1 && kind==2 && x<4 && gYukinoButtons){
                yukino_hid_key((int)x,(int)down);status=0;
            }
            yukino_qemu_input[7]=status;
            __atomic_store_n(&yukino_qemu_input[6],seq,__ATOMIC_RELEASE);
        }
        sender->setTimeoutMS(8);return;
    }
    if(!self->fHardware){
        IORegistryEntry *chosen=IORegistryEntry::fromPath("/chosen",gIODTPlane);
        if(chosen){
            OSData *fwreg=OSDynamicCast(OSData,chosen->getProperty("chopin-fw-reg"));
            if(fwreg && fwreg->getLength()==16){
                const uint64_t *pair=(const uint64_t *)fwreg->getBytesNoCopy();
                yukino_touch_set_fw_reg(pair[0],pair[1]);
            }
            chosen->release();
        }
        self->fHardware=yukino_touch_open(touch_delay);
        if(self->fHardware!=1)return;
        self->setProperty("YukinoInputBackend","Goodix SPI6");
    }
    if (yukino_display_is_off()) {
        sender->setTimeoutMS(100);
        return;
    }
    struct lk_touch_frame report;
    int status=yukino_touch_poll(&report);
    if(status<0){
        /* Linux keeps servicing subsequent packets after a bad checksum or
         * an unsupported firmware request. An uncertain bus/ACK operation
         * still ends ownership; never retry that transaction. */
        if(status==-2 || status==-3){
            struct lk_touch_frame released={0};self->frame(released,1,1);
            IOLog("YukinoXNU HID: touch stopped after transport error %d\n",status);
            return;
        }
        if(self->fErrors<8 && ++self->fErrors==8){
            struct lk_touch_frame released={0};self->frame(released,1,1);
            IOLog("YukinoXNU HID: invalid touch packets dropped; polling continues\n");
        }
    }else{
        self->fErrors=0;
        if(status==1){
            if(report.mask)yukino_cpu_boost_hint();
            lk_u32 max_x,max_y;yukino_touch_bounds(&max_x,&max_y);
            self->frame(report,max_x,max_y);
            if(report.mask && !self->fFirstFrame){self->fFirstFrame=true;IOLog("YukinoXNU HID: first physical touch frame received\n");}
        }
    }
    sender->setTimeoutMS(status<0 ? 32:4);
}

void YukinoHIDTouch::touch(int finger,bool down,int x,int y)
{
    struct lk_framebuffer fb;
    if(finger<0 || finger>=10 || yukino_console_framebuffer(&fb) || fb.width>65535 || fb.height>65535)return;
    struct lk_touch_frame report={0};
    IOLockLock(fLock);
    struct lk_xnu_viewport viewport;
    if((fFullCanvas ? lk_xnu_viewport_panel:lk_xnu_viewport_fill)
        (fb.width,fb.height,fCanvasW?fCanvasW:fb.width,fCanvasH?fCanvasH:fb.height,&viewport)){
        IOLockUnlock(fLock);return;
    }
    for(unsigned i=0;i<10;++i){
        if(fDown[i])report.mask|=1U<<i;
        report.x[i]=(lk_u16)lk_xnu_viewport_pixel(fX[i],fb.width,viewport.x,viewport.width);
        report.y[i]=(lk_u16)lk_xnu_viewport_pixel(fY[i],fb.height,viewport.y,viewport.height);
    }
    IOLockUnlock(fLock);
    if(down)report.mask|=1U<<finger;else report.mask&=~(1U<<finger);
    report.x[finger]=(lk_u16)(x<0 ? 0:x>=(int)fb.width ? fb.width-1:(unsigned)x);
    report.y[finger]=(lk_u16)(y<0 ? 0:y>=(int)fb.height ? fb.height-1:(unsigned)y);
    frame(report,fb.width,fb.height);
}

/* One controller packet becomes one complete multi-contact HID collection.
 * Keep edge identity through release so UIKit can recognize home gestures. */
void YukinoHIDTouch::frame(const struct lk_touch_frame &report,UInt32 max_x,UInt32 max_y)
{
    if(!max_x || !max_y || (report.mask&~0x3ffU))return;
    struct lk_framebuffer fb;if(yukino_console_framebuffer(&fb))return;
    IOFixed nx[10],ny[10];bool edge[10],changed=false;
    IOLockLock(fLock);
    for(unsigned i=0;i<10;++i){
        bool down=(report.mask&(1U<<i))!=0;
        unsigned x=report.x[i]>=max_x ? max_x-1:report.x[i];
        unsigned y=report.y[i]>=max_y ? max_y-1:report.y[i];
        struct lk_xnu_viewport viewport;
        if((fFullCanvas ? lk_xnu_viewport_panel:lk_xnu_viewport_fill)
            (fb.width,fb.height,fCanvasW?fCanvasW:fb.width,fCanvasH?fCanvasH:fb.height,&viewport)){
            IOLockUnlock(fLock);return;
        }
        nx[i]=down ? (IOFixed)lk_xnu_viewport_axis(x,max_x,fb.width,viewport.x,viewport.width):fX[i];
        ny[i]=down ? (IOFixed)lk_xnu_viewport_axis(y,max_y,fb.height,viewport.y,viewport.height):fY[i];
        edge[i]=fEdge[i];
        if(!fDown[i] && down){
            edge[i]=x<(uint64_t)48*max_x/fb.width || x>=(uint64_t)(fb.width-48)*max_x/fb.width ||
                    y<(uint64_t)48*max_y/fb.height || y>=(uint64_t)(fb.height-48)*max_y/fb.height;
        }
        changed|=(down!=fDown[i]) || (down && (nx[i]!=fX[i] || ny[i]!=fY[i]));
    }
    if(!changed){IOLockUnlock(fLock);return;}
    uint64_t now=mach_absolute_time();
    IOHIDEvent *collection=IOHIDEvent::digitizerEvent(now,0,kIOHIDDigitizerTransducerTypeHand,false,0,0,0);
    if(!collection){IOLockUnlock(fLock);return;}
    collection->setIntegerValue(kIOHIDEventFieldDigitizerCollection,TRUE);
    UInt32 all=0;bool position=false;
    for(unsigned i=0;i<10;++i){
        bool down=(report.mask&(1U<<i))!=0;
        if(!down && !fDown[i])continue;
        IOHIDEvent *child=IOHIDEvent::digitizerEvent(now,i+2,kIOHIDDigitizerTransducerTypeFinger,down,down ? 1:0,nx[i],ny[i]);
        if(!child){collection->release();IOLockUnlock(fLock);return;}
        UInt32 mask=edge[i] ? kIOHIDDigitizerEventFromEdgeTip:0;
        if(down!=fDown[i])mask|=kIOHIDDigitizerEventTouch|kIOHIDDigitizerEventRange;
        if(down && (nx[i]!=fX[i] || ny[i]!=fY[i]))mask|=kIOHIDDigitizerEventPosition;
        if(down && !fDown[i])mask|=kIOHIDDigitizerEventIdentity;
        child->setIntegerValue(kIOHIDEventFieldDigitizerIndex,i);
        child->setIntegerValue(kIOHIDEventFieldDigitizerIdentity,i+2);
        child->setIntegerValue(kIOHIDEventFieldDigitizerTouch,down);
        child->setIntegerValue(kIOHIDEventFieldDigitizerEventMask,mask);
        collection->appendChild(child);child->release();all|=mask;
        if(!position){collection->setFixedValue(kIOHIDEventFieldDigitizerX,nx[i]);collection->setFixedValue(kIOHIDEventFieldDigitizerY,ny[i]);position=true;}
    }
    for(unsigned i=0;i<10;++i){fDown[i]=(report.mask&(1U<<i))!=0;fX[i]=nx[i];fY[i]=ny[i];fEdge[i]=edge[i];}
    collection->setIntegerValue(kIOHIDEventFieldDigitizerRange,report.mask!=0);
    collection->setIntegerValue(kIOHIDEventFieldDigitizerTouch,report.mask!=0);
    collection->setIntegerValue(kIOHIDEventFieldDigitizerEventMask,all);
    collection->setIntegerValue(kIOHIDEventFieldDigitizerButtonMask,report.mask ? 1:0);
    IOLockUnlock(fLock);
    dispatchEvent(collection);collection->release();
    __atomic_add_fetch(&fSent,1,__ATOMIC_RELAXED);
}

void YukinoHIDTouch::diagnostics(lk_u32 *clients,lk_u32 *events)
{
    IOLockLock(_clientLock);*clients=_clients->getCount();IOLockUnlock(_clientLock);
    *events=__atomic_load_n(&fSent,__ATOMIC_RELAXED);
}
extern "C" void yukino_hid_touch_diagnostics(lk_u32 *clients,lk_u32 *events)
{
    *clients=*events=0;
    if(gYukinoTouch)gYukinoTouch->diagnostics(clients,events);
}

/* key: 0 power (side button), 1 volume up, 2 volume down, 3 home */
extern "C" void
yukino_hid_key(int key, int down)
{
	static const UInt32 usages[] = {
		kHIDUsage_Csmr_Power, kHIDUsage_Csmr_VolumeIncrement,
		kHIDUsage_Csmr_VolumeDecrement, kHIDUsage_Csmr_Menu,
	};

	if (gYukinoButtons && key >= 0 && key < (int)(sizeof(usages) / sizeof(usages[0]))) {
		gYukinoButtons->key(usages[key], down != 0);
	}
}

extern "C" void
yukino_hid_touch(int finger, int down, int x, int y)
{
	if (gYukinoTouch) {
		gYukinoTouch->touch(finger, down != 0, x, y);
	}
}
#if defined(__clang__)
#pragma clang attribute pop
#endif
