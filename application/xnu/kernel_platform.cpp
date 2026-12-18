/* Native ADT platform glue. Device identity and resources remain in the ADT. */
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <kern/thread.h>

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
extern "C" int yukino_psci_system(int);
extern "C" int chopin_rtc_read_utc(long long *utc_out, int raw_out[6]);
extern "C" int chopin_rtc_write_utc(long long utc, int raw_out[6]);

class YukinoPlatformExpert : public IODTPlatformExpert {
    OSDeclareDefaultStructors(YukinoPlatformExpert);
public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    void processTopLevel(IORegistryEntry *root) APPLE_KEXT_OVERRIDE;
    const char *deleteList(void) APPLE_KEXT_OVERRIDE;
    const char *excludeList(void) APPLE_KEXT_OVERRIDE;
    int haltRestart(unsigned int type) APPLE_KEXT_OVERRIDE;
    long getGMTTimeOfDay(void) APPLE_KEXT_OVERRIDE;
    void setGMTTimeOfDay(long secs) APPLE_KEXT_OVERRIDE;
    static void restartTest(void *,wait_result_t);
};

OSDefineMetaClassAndStructors(YukinoPlatformExpert, IODTPlatformExpert);

bool YukinoPlatformExpert::start(IOService *provider)
{
    if (!IODTPlatformExpert::start(provider)) return false;
    registerService();
    IOLog("YukinoXNU: native ADT platform registered\n");
    /* Explicit QEMU RAM-canvas fixture only. Never arm a physical-phone
     * restart from a test argument, and never install a pretend reset hook. */
    int test=0;DTEntry node;const void *value;unsigned length;
    if(PE_parse_boot_argn("yukino-restart-selftest",&test,sizeof(test)) && (test>=1 && test<=4) &&
       SecureDTLookupEntry(NULL,"/yukino-framebuffer",&node)==kSuccess &&
       SecureDTGetProperty(node,"compatible",&value,&length)==kSuccess &&
       length==sizeof("yukino,ram-framebuffer") && !memcmp(value,"yukino,ram-framebuffer",length)){
        thread_t thread;
        if(kernel_thread_start(restartTest,(void *)(uintptr_t)test,&thread)!=KERN_SUCCESS)
            panic("YN:rst thr");
        thread_deallocate(thread);
    }
    return true;
}

void YukinoPlatformExpert::restartTest(void *arg,wait_result_t)
{
    IOSleep(5000);
    if((uintptr_t)arg==4){
        /* Exercise the real rejection path and failure-only diagnostics.
         * The kernel-thread map makes this stack source a valid map address;
         * copy_validate must reject destination1 before reading/copying it. */
        char source[64]={0};
        (void)(copyin)((user_addr_t)source,(void *)(uintptr_t)1,35);
        panic("YN:copyio ret");
    }
    if((uintptr_t)arg==3)panic("YN:panic-halt");
    unsigned type=(uintptr_t)arg==2 ? kPEHaltCPU:kPERestartCPU;
    IOLog("YN:rst req=%u\n",type);
    int error=PEHaltRestart(type);
    panic("YN:rst ret=%d",error);
}

int YukinoPlatformExpert::haltRestart(unsigned int type)
{
    if(type==kPEPanicRestartCPU || type==kPEPanicRestartCPUNoCallouts){
        int hold=0;
        if(PE_parse_boot_argn("yukino-panic-halt",&hold,sizeof(hold)) && hold==1){
            /* Diagnostic stop after XNU collected its panic log. Never return
             * into a damaged kernel or invoke the firmware reset operation. */
            kprintf("YukinoXNU: PANIC HALTED; automatic panic reset blocked\n");
            printf("YukinoXNU: PANIC HALTED; automatic panic reset blocked\n");
            __asm__ volatile("msr daifset, #0xf" ::: "memory");
            for(;;)__asm__ volatile("wfe" ::: "memory");
        }
    }
    switch(type){
    case kPEHaltCPU:case kPEUPSDelayHaltCPU:
    case kPERestartCPU:case kPEPanicRestartCPU:case kPEPanicRestartCPUNoCallouts:{
        int off=type==kPEHaltCPU || type==kPEUPSDelayHaltCPU;
        IOLog("YukinoXNU: PSCI system %s requested type=%u\n",off ? "off":"reset",type);
        int error=yukino_psci_system(off);
        IOLog("YukinoXNU: PSCI system call returned %d; firmware did not complete %s\n",error,off ? "off":"reset");
        return -1;
    }
    default:return IODTPlatformExpert::haltRestart(type);
    }
}

const char *YukinoPlatformExpert::deleteList(void) { return "()"; }
const char *YukinoPlatformExpert::excludeList(void)
{
    return "('chosen', 'defaults', 'cpus', 'options')";
}

void YukinoPlatformExpert::processTopLevel(IORegistryEntry *root)
{
    /* Publish actual CPU nubs without requiring Apple's NVRAM /options node. */
    IORegistryEntry *cpus = root->childFromPath("cpus", gIODTPlane);
    if (cpus) {
        createNubs(this, IODTFindMatchingEntries(cpus, kIODTExclusive, NULL));
        cpus->release();
    }
    createNubs(this, IODTFindMatchingEntries(root, kIODTExclusive, excludeList()));
    IORegistryEntry *armio=root->childFromPath("arm-io",gIODTPlane);
    if(armio){
        createNubs(this,IODTFindMatchingEntries(armio,kIODTExclusive,"('gic', 'uart0')"));
        armio->release();
    }
}


extern "C" {
char chopin_rtc_boot_log[96];
int chopin_is_qemu=1;
void chopin_fmt_d(const int d[6], char out[20]);
}

long YukinoPlatformExpert::getGMTTimeOfDay(void)
{
    DTEntry node;const void *value;unsigned length;
    bool real_hw=(SecureDTLookupEntry(NULL,"/yukino-storage",&node)==kSuccess &&
        SecureDTGetProperty(node,"compatible",&value,&length)==kSuccess &&
        length==sizeof("mediatek,mt6893-ufshci") &&
        !memcmp(value,"mediatek,mt6893-ufshci",length));
    if(!real_hw){
        chopin_is_qemu=1;
        snprintf(chopin_rtc_boot_log,sizeof(chopin_rtc_boot_log),"YN:rtc qemu 0");
        IOLog("%s\n",chopin_rtc_boot_log);
        return 0;
    }
    chopin_is_qemu=0;
    int r[6]={0};long long utc=0;char rs[20];
    int rc=chopin_rtc_read_utc(&utc,r);
    long ret=(rc || utc<=0)?0:(long)utc;
    chopin_fmt_d(r,rs);
    snprintf(chopin_rtc_boot_log,sizeof(chopin_rtc_boot_log),"YN:rtc hw %d %s %lld",rc,rs,(long long)ret);
    IOLog("%s\n",chopin_rtc_boot_log);
    return ret;
}

void YukinoPlatformExpert::setGMTTimeOfDay(long secs)
{
    if (chopin_is_qemu || secs <= 0) return;
    long long cur_utc = 0;
    int cur_rc = chopin_rtc_read_utc(&cur_utc, NULL);
    long long diff = (cur_rc == 0) ? ((long long)secs - cur_utc) : 999999LL;
    if (diff < 0) diff = -diff;
    if (cur_rc == 0 && diff < 2) return;
    int r[6] = {0};
    char rs[20];
    int rc = chopin_rtc_write_utc((long long)secs, r);
    chopin_fmt_d(r, rs);
    printf("YN:rtcw %d %s %ld\n", rc, rs, secs);
}
#pragma clang attribute pop
