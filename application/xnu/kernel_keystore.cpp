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

 * iOS 16.7 ABI selectors and DER state format adapted from ios-sweet
 * 45263bee51df, patch 0038 and 0055. This is an opt-in unprotected test
 * service, not SEP, persistent key storage or a cryptographic provider.
 */
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <lk/xnu_user_memory.h>
#include <lk/xnu_keybag_state.h>
#include <pexpert/pexpert.h>
#include <sys/proc.h>

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

class AppleKeyStore : public IOService {
    OSDeclareDefaultStructors(AppleKeyStore);
public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(AppleKeyStore, IOService);
bool AppleKeyStore::start(IOService *provider)
{
    int ios=0,test=0;
    if(!PE_parse_boot_argn("yukino-ios-userland",&ios,sizeof(ios)) || ios!=1 ||
       !PE_parse_boot_argn("yukino-aks-test",&test,sizeof(test)) || test!=1 ||
       !IOService::start(provider))return false;
    setProperty(kIOUserClientClassKey,"AppleKeyStoreUserClient");
    registerService();
    IOLog("YukinoXNU: AppleKeyStore test service, no passcode (MKB=3); no SEP or protected keys\n");
    return true;
}
class AppleKeyStoreUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AppleKeyStoreUserClient);
    bool administrator,audit,state_logged;
public:
    bool initWithTask(task_t,void *,UInt32,OSDictionary *) APPLE_KEXT_OVERRIDE;
    IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t,IOExternalMethodArguments *,IOExternalMethodDispatch *,
                           OSObject *,void *) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(AppleKeyStoreUserClient,IOUserClient);
bool AppleKeyStoreUserClient::initWithTask(task_t task,void *security,UInt32 type,OSDictionary *props)
{
    if(type || !task || !IOUserClient::initWithTask(task,security,type,props))return false;
    administrator=clientHasPrivilege(task,kIOClientPrivilegeAdministrator)==kIOReturnSuccess;
    int enabled=0;PE_parse_boot_argn("yukino-aks-audit",&enabled,sizeof(enabled));
    audit=enabled==1;state_logged=false;
    if(audit){
        char name[32]={0};proc_name(proc_selfpid(),name,sizeof(name));
        IOLog("YukinoXNU: AKS client %s mode=%s\n",name,administrator ? "administrator":"state-only");
    }
    return true;
}
IOReturn AppleKeyStoreUserClient::clientClose(void)
{terminate();return kIOReturnSuccess;}
static IOReturn state_out(IOExternalMethodArguments *a)
{
    uint8_t data[128];unsigned n=lk_xnu_test_keybag_state(data,sizeof(data));
    if(!n)return kIOReturnNoSpace;
    if(a->structureOutputDescriptor){
        if(a->structureOutputDescriptor->getLength()<n)return kIOReturnNoSpace;
        if(a->structureOutputDescriptor->getLength()>4096)return kIOReturnBadArgument;
        YukinoUserMemory output(a->structureOutputDescriptor,kIODirectionIn);
        if(output.status()!=kIOReturnSuccess)return output.status();
        if(a->structureOutputDescriptor->writeBytes(0,data,n)!=n)return kIOReturnVMError;
        a->structureOutputDescriptorSize=n;
    }else{
        if(!a->structureOutput || a->structureOutputSize<n)return kIOReturnNoSpace;
        memcpy(a->structureOutput,data,n);a->structureOutputSize=n;
    }
    a->scalarOutputCount=0;return kIOReturnSuccess;
}
static IOReturn aks_read_in(IOExternalMethodArguments *a,uint8_t *buf,uint32_t cap,uint32_t *out_len)
{
    if(a->structureInputDescriptor){
        IOByteCount len=a->structureInputDescriptor->getLength();
        if(len>cap)return kIOReturnBadArgument;
        if(len==0){*out_len=0;return kIOReturnSuccess;}
        YukinoUserMemory input(a->structureInputDescriptor,kIODirectionOut);
        if(input.status()!=kIOReturnSuccess)return input.status();
        if(a->structureInputDescriptor->readBytes(0,buf,len)!=len)return kIOReturnVMError;
        *out_len=(uint32_t)len;return kIOReturnSuccess;
    }
    if(!a->structureInput || a->structureInputSize==0){*out_len=0;return kIOReturnSuccess;}
    if(a->structureInputSize>cap)return kIOReturnBadArgument;
    memcpy(buf,a->structureInput,a->structureInputSize);
    *out_len=a->structureInputSize;return kIOReturnSuccess;
}
static IOReturn aks_write_out(IOExternalMethodArguments *a,const uint8_t *data,uint32_t n)
{
    if(a->structureOutputDescriptor){
        if(a->structureOutputDescriptor->getLength()<n)return kIOReturnNoSpace;
        if(a->structureOutputDescriptor->getLength()>4096)return kIOReturnBadArgument;
        YukinoUserMemory output(a->structureOutputDescriptor,kIODirectionIn);
        if(output.status()!=kIOReturnSuccess)return output.status();
        if(a->structureOutputDescriptor->writeBytes(0,data,n)!=n)return kIOReturnVMError;
        a->structureOutputDescriptorSize=n;return kIOReturnSuccess;
    }
    if(!a->structureOutput || a->structureOutputSize<n)return kIOReturnNoSpace;
    memcpy(a->structureOutput,data,n);a->structureOutputSize=n;return kIOReturnSuccess;
}
static uint8_t aks_sw_mask(uint32_t keyclass,uint32_t idx)
{
    uint64_t x=0x59554b494e4f414bULL ^ ((uint64_t)keyclass<<32) ^ ((uint64_t)idx*0x9e3779b97f4a7c15ULL);
    x=(x^(x>>30))*0xbf58476d1ce4e5b9ULL;
    x=(x^(x>>27))*0x94d049bb133111ebULL;
    x=x^(x>>31);
    return (uint8_t)(x&0xffU);
}
static uint16_t aks_sw_tag(uint32_t keyclass,const uint8_t *plain,uint32_t len)
{
    uint32_t h=2166136261U;
    h=(h^(uint8_t)(keyclass&0xffU))*16777619U;
    h=(h^(uint8_t)((keyclass>>8)&0xffU))*16777619U;
    h=(h^(uint8_t)(len&0xffU))*16777619U;
    h=(h^(uint8_t)((len>>8)&0xffU))*16777619U;
    for(uint32_t i=0;i<len;++i)h=(h^plain[i])*16777619U;
    return (uint16_t)((h^(h>>16))&0xffffU);
}
static volatile SInt32 yukino_aks_wrap_logs,yukino_aks_unwrap_logs;
static IOReturn aks_wrap_key_sw(IOExternalMethodArguments *a)
{
    uint8_t in_buf[512],out_buf[520];uint32_t in_len=0;
    IOReturn r=aks_read_in(a,in_buf,sizeof(in_buf),&in_len);
    if(r!=kIOReturnSuccess)return r;
    uint32_t keyclass=a->scalarInputCount>=2 ? (uint32_t)a->scalarInput[1]:0;
    if(in_len==0){
        if(a->scalarOutputCount>=1){a->scalarOutput[0]=keyclass;a->scalarOutputCount=1;}
        else{a->scalarOutputCount=0;}
        if(a->structureOutputDescriptor)a->structureOutputDescriptorSize=0;
        a->structureOutputSize=0;return kIOReturnSuccess;
    }
    uint16_t tag=aks_sw_tag(keyclass,in_buf,in_len);
    out_buf[0]=0x59;out_buf[1]=0x4b;out_buf[2]=0x57;out_buf[3]=0x31;
    out_buf[4]=(uint8_t)(keyclass&0xffU);out_buf[5]=(uint8_t)((keyclass>>8)&0xffU);
    out_buf[6]=(uint8_t)(tag&0xffU);out_buf[7]=(uint8_t)((tag>>8)&0xffU);
    for(uint32_t i=0;i<in_len;++i)out_buf[8+i]=(uint8_t)(in_buf[i]^aks_sw_mask(keyclass,i));
    r=aks_write_out(a,out_buf,in_len+8);
    if(r!=kIOReturnSuccess)return r;
    if(a->scalarOutputCount>=1){a->scalarOutput[0]=keyclass;a->scalarOutputCount=1;}
    else{a->scalarOutputCount=0;}
    if(OSIncrementAtomic(&yukino_aks_wrap_logs)<8){
        char name[32]={0};proc_name(proc_selfpid(),name,sizeof(name));
        IOLog("YukinoXNU: AKS wrap %s cls=%u len=%u->%u ok\n",name,keyclass,in_len,in_len+8);
    }
    return kIOReturnSuccess;
}
static IOReturn aks_unwrap_key_sw(IOExternalMethodArguments *a)
{
    uint8_t in_buf[520],out_buf[512];uint32_t in_len=0;
    IOReturn r=aks_read_in(a,in_buf,sizeof(in_buf),&in_len);
    if(r!=kIOReturnSuccess)return r;
    uint32_t keyclass=a->scalarInputCount>=2 ? (uint32_t)a->scalarInput[1]:0;
    if(in_len<9 || in_buf[0]!=0x59 || in_buf[1]!=0x4b || in_buf[2]!=0x57 || in_buf[3]!=0x31){
        if(OSIncrementAtomic(&yukino_aks_unwrap_logs)<8){
            char name[32]={0};proc_name(proc_selfpid(),name,sizeof(name));
            IOLog("YukinoXNU: AKS unwrap %s cls=%u len=%u bad-hdr\n",name,keyclass,in_len);
        }
        return kIOReturnError;
    }
    uint16_t hdr_cls=(uint16_t)((uint32_t)in_buf[4]|((uint32_t)in_buf[5]<<8));
    uint16_t hdr_tag=(uint16_t)((uint32_t)in_buf[6]|((uint32_t)in_buf[7]<<8));
    if(hdr_cls!=(uint16_t)(keyclass&0xffffU))return kIOReturnError;
    uint32_t plain_len=in_len-8;
    for(uint32_t i=0;i<plain_len;++i)out_buf[i]=(uint8_t)(in_buf[8+i]^aks_sw_mask(keyclass,i));
    if(aks_sw_tag(keyclass,out_buf,plain_len)!=hdr_tag)return kIOReturnError;
    r=aks_write_out(a,out_buf,plain_len);
    if(r!=kIOReturnSuccess)return r;
    a->scalarOutputCount=0;
    if(OSIncrementAtomic(&yukino_aks_unwrap_logs)<8){
        char name[32]={0};proc_name(proc_selfpid(),name,sizeof(name));
        IOLog("YukinoXNU: AKS unwrap %s cls=%u len=%u->%u ok\n",name,keyclass,in_len,plain_len);
    }
    return kIOReturnSuccess;
}
IOReturn AppleKeyStoreUserClient::externalMethod(uint32_t selector,IOExternalMethodArguments *a,
        __unused IOExternalMethodDispatch *dispatch,__unused OSObject *target,__unused void *reference)
{
    if(!a || a->asyncWakePort || a->scalarInputCount>8 || a->scalarOutputCount>8 ||
       (a->scalarInputCount && !a->scalarInput) || (a->scalarOutputCount && !a->scalarOutput))
        return kIOReturnBadArgument;
    if(!administrator && !lk_xnu_test_keybag_public_selector(selector)){
        char name[32]={0};proc_name(proc_selfpid(),name,sizeof(name));
        IOLog("YukinoXNU: AKS deny %s selector=%u\n",name,selector);
        return kIOReturnNotPrivileged;
    }
    switch(selector){
    case 14: // get system bag; handle zero is the test device bag
    case 7:  // lock state: unlocked since boot
    case 103: // notification state is set
        if(a->scalarOutputCount<1)return kIOReturnNoSpace;
        a->scalarOutput[0]=selector==7 ? LK_XNU_TEST_AKS_STATE:selector==103 ? 1:0;
        a->scalarOutputCount=1;a->structureOutputSize=0;return kIOReturnSuccess;
    case 17:case 35:{
        IOReturn result=state_out(a);
        if(audit && !state_logged){
            state_logged=true;char name[32]={0};proc_name(proc_selfpid(),name,sizeof(name));
            IOLog("YukinoXNU: AKS query %s selector=%u result=0x%x ss=%u sls=%u\n",name,selector,result,
                LK_XNU_TEST_AKS_STATE,LK_XNU_TEST_MKB_NO_PASSCODE);
        }
        return result;
    }
    case 0:case 9:case 12:case 13: // open, unlock, and no-op lock on unprotected test bag
    case 26:case 27:case 101:case 102:case 55: // volatile assertions/notifications
        a->scalarOutputCount=0;a->structureOutputSize=0;return kIOReturnSuccess;
    case 10: // aks_wrap_key
        return aks_wrap_key_sw(a);
    case 11: // aks_unwrap_key
        return aks_unwrap_key_sw(a);
    case 23:{ // aks_get_bag_uuid
        static const uint8_t uuid[16]={0x59,0x55,0x4b,0x49,0x4e,0x4f,0x4b,0x42,0x80,0x01,0x20,0x48,0x03,0x92,0x00,0x01};
        IOReturn r=aks_write_out(a,uuid,sizeof(uuid));
        if(r!=kIOReturnSuccess)return r;
        a->scalarOutputCount=0;
        return kIOReturnSuccess;
    }
    default:{
        char name[32]={0};proc_name(proc_selfpid(),name,sizeof(name));
        IOLog("YukinoXNU: AKS test %s selector=%u unsupported\n",name,selector);
        return kIOReturnUnsupported;
    }
    }
}

class AppleIPAppender : public IOService {
    OSDeclareDefaultStructors(AppleIPAppender);
public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(AppleIPAppender, IOService);
bool AppleIPAppender::start(IOService *provider)
{
    int ios=0;
    if(!PE_parse_boot_argn("yukino-ios-userland",&ios,sizeof(ios)) || ios!=1 ||
       !IOService::start(provider))return false;
    setName("AppleIPAppender");
    setProperty(kIOUserClientClassKey,"AppleIPAppenderUserClient");
    registerService();
    IOLog("YukinoXNU: AppleIPAppender stub registered\n");
    return true;
}

static IOReturn yukino_zero_external_method(uint32_t selector,IOExternalMethodArguments *a,
                                            uint32_t max_selector,const char *service_name)
{
    if(!a || a->asyncWakePort || a->scalarInputCount>16 || a->scalarOutputCount>16 ||
       (a->scalarInputCount && !a->scalarInput) || (a->scalarOutputCount && !a->scalarOutput))
        return kIOReturnBadArgument;
    if(selector>max_selector){
        IOLog("YukinoXNU: %s selector=%u unsupported\n",service_name,selector);
        return kIOReturnUnsupported;
    }
    for(uint32_t i=0;i<a->scalarOutputCount;++i)a->scalarOutput[i]=0;
    if(a->structureOutputDescriptor)a->structureOutputDescriptorSize=0;
    if(a->structureOutput && a->structureOutputSize>0){
        memset(a->structureOutput,0,a->structureOutputSize);
        a->structureOutputSize=0;
    }
    return kIOReturnSuccess;
}

class AppleIPAppenderUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AppleIPAppenderUserClient);
public:
    bool initWithTask(task_t,void *,UInt32,OSDictionary *) APPLE_KEXT_OVERRIDE;
    IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t,IOExternalMethodArguments *,IOExternalMethodDispatch *,
                           OSObject *,void *) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(AppleIPAppenderUserClient,IOUserClient);
bool AppleIPAppenderUserClient::initWithTask(task_t task,void *security,UInt32 type,OSDictionary *props)
{
    if(type || !task || !IOUserClient::initWithTask(task,security,type,props))return false;
    return true;
}
IOReturn AppleIPAppenderUserClient::clientClose(void)
{terminate();return kIOReturnSuccess;}
IOReturn AppleIPAppenderUserClient::externalMethod(uint32_t selector,IOExternalMethodArguments *a,
        __unused IOExternalMethodDispatch *dispatch,__unused OSObject *target,__unused void *reference)
{
    return yukino_zero_external_method(selector,a,24,"AppleIPAppender");
}

static volatile SInt32 yukino_ns_reg,yukino_ns_uc,yukino_ns_sp;

/* Minimal IONetworkStack stub so configd finishes InterfaceNamer busy-wait. */
class IONetworkStack : public IOService {
    OSDeclareDefaultStructors(IONetworkStack);
public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(IONetworkStack, IOService);
bool IONetworkStack::start(IOService *provider)
{
    int ios=0;
    if(!PE_parse_boot_argn("yukino-ios-userland",&ios,sizeof(ios)) || ios!=1 ||
       !IOService::start(provider))return false;
    setName("IONetworkStack");
    setProperty(kIOUserClientClassKey,"IONetworkStackUserClient");
    registerService();
    OSIncrementAtomic(&yukino_ns_reg);
    IOLog("YukinoXNU: IONetworkStack stub registered\n");
    return true;
}
IOReturn IONetworkStack::setProperties(__unused OSObject *properties)
{OSIncrementAtomic(&yukino_ns_sp);return kIOReturnSuccess;}

/* UserClient for IONetworkStack accepting IOServiceOpen(type=0) and IOConnectSetCFProperties. */
class IONetworkStackUserClient : public IOUserClient {
    OSDeclareDefaultStructors(IONetworkStackUserClient);
public:
    bool initWithTask(task_t,void *,UInt32,OSDictionary *) APPLE_KEXT_OVERRIDE;
    IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
    IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t,IOExternalMethodArguments *,IOExternalMethodDispatch *,
                           OSObject *,void *) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(IONetworkStackUserClient,IOUserClient);
bool IONetworkStackUserClient::initWithTask(task_t task,void *security,UInt32 type,OSDictionary *props)
{
    if(type || !task || !IOUserClient::initWithTask(task,security,type,props))return false;
    OSIncrementAtomic(&yukino_ns_uc);
    return true;
}
IOReturn IONetworkStackUserClient::clientClose(void)
{terminate();return kIOReturnSuccess;}
IOReturn IONetworkStackUserClient::setProperties(__unused OSObject *properties)
{OSIncrementAtomic(&yukino_ns_sp);return kIOReturnSuccess;}
IOReturn IONetworkStackUserClient::externalMethod(uint32_t selector,IOExternalMethodArguments *a,
        __unused IOExternalMethodDispatch *dispatch,__unused OSObject *target,__unused void *reference)
{
    return yukino_zero_external_method(selector,a,24,"IONetworkStack");
}

/* Format IONetworkStack counters and current IOKit busy leaves for serial logs. */
extern "C" void
yukino_iokit_busy_summary(char *buf,size_t cap)
{
    if(!buf || cap==0)return;
    IOService *root=IOService::getServiceRoot();
    if(!root || !gIOServicePlane){
        snprintf(buf,cap,"ns=%d/%d/%d rb=null",(int)yukino_ns_reg,(int)yukino_ns_uc,(int)yukino_ns_sp);
        return;
    }
    int n=snprintf(buf,cap,"ns=%d/%d/%d rb=%u busy=[",
        (int)yukino_ns_reg,(int)yukino_ns_uc,(int)yukino_ns_sp,(unsigned)root->getBusyState());
    if(n<0 || (size_t)n>=cap)return;
    OSPtr<IORegistryIterator> iter=IORegistryIterator::iterateOver(root,gIOServicePlane,kIORegistryIterateRecursively);
    int leaves=0;
    if(iter){
        IORegistryEntry *entry;
        while((entry=iter->getNextObject())!=NULL){
            IOService *svc=OSDynamicCast(IOService,entry);
            if(!svc)continue;
            UInt32 b=svc->getBusyState();
            if(!b)continue;
            bool child_busy=false;
            OSPtr<OSIterator> citer=svc->getChildIterator(gIOServicePlane);
            if(citer){
                OSObject *cobj;
                while((cobj=citer->getNextObject())!=NULL){
                    IOService *csvc=OSDynamicCast(IOService,cobj);
                    if(csvc && csvc->getBusyState()){child_busy=true;break;}
                }
            }
            if(!child_busy && leaves<8 && (size_t)n<cap-24){
                const char *nm=svc->getName();
                int w=snprintf(buf+n,cap-(size_t)n,"%s%.24s(%u)",leaves ? ",":"",nm ? nm:"?",(unsigned)b);
                if(w>0)n+=w;
                ++leaves;
            }
        }
    }
    if(leaves==0 && root->getBusyState() && (size_t)n<cap-12){
        int w=snprintf(buf+n,cap-(size_t)n,"root(%u)",(unsigned)root->getBusyState());
        if(w>0)n+=w;
    }
    if((size_t)n<cap-2){buf[n++]=']';buf[n]='\0';}
    else{buf[cap-2]=']';buf[cap-1]='\0';}
}

#pragma clang attribute pop
