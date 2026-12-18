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

 * iOS 16.7 diagnostic watchdog ABI adapted from ios-sweet 45263bee51df,
 * patches 0040/0045. Explicit test mode only: no hardware reset guarantee.
 */
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <lk/xnu_user_memory.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <pexpert/pexpert.h>

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

class IOWatchdog : public IOService {
    OSDeclareDefaultStructors(IOWatchdog);
public:
    bool start(IOService *) APPLE_KEXT_OVERRIDE;
    IOReturn setProperties(OSObject *) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(IOWatchdog,IOService);
bool IOWatchdog::start(IOService *provider)
{
    int ios=0,test=0;
    if(!PE_parse_boot_argn("yukino-ios-userland",&ios,sizeof(ios)) || ios!=1 ||
       !PE_parse_boot_argn("yukino-watchdog-test",&test,sizeof(test)) || test!=1 ||
       !IOService::start(provider))return false;
    setProperty(kIOUserClientClassKey,"IOWatchdogUserClient");
    setProperty("IOPMUPrimary",1,32);
    setProperty("YukinoDiagnosticOnly",kOSBooleanTrue);
    registerService();
    IOLog("YukinoXNU: diagnostic watchdog ABI, hardware monitoring unavailable\n");
    return true;
}
IOReturn IOWatchdog::setProperties(OSObject *object)
{
    if(IOUserClient::clientHasPrivilege(current_task(),kIOClientPrivilegeAdministrator)!=kIOReturnSuccess)
        return kIOReturnNotPrivileged;
    OSDictionary *dict=OSDynamicCast(OSDictionary,object);
    if(!dict || dict->getCount()>16)return kIOReturnBadArgument;
    OSCollectionIterator *iter=OSCollectionIterator::withCollection(dict);
    if(!iter)return kIOReturnNoMemory;
    // Preserve diagnostic boot-stage values; never turn these into MMIO writes.
    while(OSObject *entry=iter->getNextObject()){
        const OSSymbol *key=OSDynamicCast(OSSymbol,entry);
        if(!key || !OSDynamicCast(OSNumber,dict->getObject(key))){iter->release();return kIOReturnUnsupported;}
        setProperty(key,dict->getObject(key));
    }
    iter->release();return kIOReturnSuccess;
}
class IOWatchdogUserClient : public IOUserClient {
    OSDeclareDefaultStructors(IOWatchdogUserClient);
    uint32_t logged;
public:
    bool initWithTask(task_t,void *,UInt32,OSDictionary *) APPLE_KEXT_OVERRIDE;
    IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t,IOExternalMethodArguments *,IOExternalMethodDispatch *,
                           OSObject *,void *) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(IOWatchdogUserClient,IOUserClient);
bool IOWatchdogUserClient::initWithTask(task_t task,void *security,UInt32 type,OSDictionary *props)
{
    logged=0;
    return type==1 && task && clientHasPrivilege(security,kIOClientPrivilegeAdministrator)==kIOReturnSuccess &&
        IOUserClient::initWithTask(task,security,type,props);
}
IOReturn IOWatchdogUserClient::clientClose(void)
{terminate();return kIOReturnSuccess;}
IOReturn IOWatchdogUserClient::externalMethod(uint32_t selector,IOExternalMethodArguments *a,
        __unused IOExternalMethodDispatch *dispatch,__unused OSObject *target,__unused void *reference)
{
    if(!a || a->asyncWakePort || a->scalarInputCount>8 || a->scalarOutputCount>8 ||
       (a->scalarInputCount && !a->scalarInput) || (a->scalarOutputCount && !a->scalarOutput) ||
       a->structureInputSize>4096 || a->structureOutputSize>4096 ||
       (a->structureInputDescriptor && a->structureInputDescriptor->getLength()>4096))return kIOReturnBadArgument;
    switch(selector){
    case 0:case 1:case 2:case 3:case 4:case 5:case 9:break;
    default:return kIOReturnUnsupported;
    }
    if(!(logged & (1U<<selector))){
        logged|=1U<<selector;
        IOLog("YukinoXNU: diagnostic watchdog selector=%u in=%u/%u out=%u/%u\n",
              selector,a->scalarInputCount,a->structureInputSize,a->scalarOutputCount,a->structureOutputSize);
    }
    for(unsigned i=0;i<a->scalarOutputCount;++i)a->scalarOutput[i]=0;
    if(a->structureOutputDescriptor){
        IOByteCount len=a->structureOutputDescriptor->getLength();
        if(len>4096)return kIOReturnBadArgument;
        YukinoUserMemory output(a->structureOutputDescriptor,kIODirectionIn);
        if(output.status()!=kIOReturnSuccess)return output.status();
        static const uint8_t zero[128]={0};
        for(IOByteCount offset=0;offset<len;offset+=sizeof(zero)){
            IOByteCount n=len-offset;if(n>sizeof(zero))n=sizeof(zero);
            if(a->structureOutputDescriptor->writeBytes(offset,zero,n)!=n)return kIOReturnVMError;
        }
        a->structureOutputDescriptorSize=(uint32_t)len;
    }else if(a->structureOutputSize){
        if(!a->structureOutput)return kIOReturnBadArgument;
        bzero(a->structureOutput,a->structureOutputSize);
    }
    return kIOReturnSuccess;
}

#pragma clang attribute pop
