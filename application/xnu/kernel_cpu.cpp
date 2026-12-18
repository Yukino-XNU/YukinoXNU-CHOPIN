/* Native PSCI SMP through IOCPU; all cores use the architected timer/GIC. */
#include <IOKit/IOCPU.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <kern/clock.h>
#include <kern/processor.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <mach/mach_time.h>
extern "C" {
#include <lk/xnu_irq.h>

void yukino_secondary_entry(void);
boolean_t yukino_cpu_signal_ready(unsigned int);
processor_t thread_bind(processor_t);
}

class YukinoCPU : public IOCPU {
    OSDeclareDefaultStructors(YukinoCPU);
    const OSSymbol *cpuName = NULL;
    uint32_t initialized = 0;
public:
    static void startAll(void *, wait_result_t);
    static void debugStatus(uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *, int32_t *);
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    void free(void) APPLE_KEXT_OVERRIDE;
    void initCPU(bool boot) APPLE_KEXT_OVERRIDE;
    void quiesceCPU(void) APPLE_KEXT_OVERRIDE;
    kern_return_t startCPU(vm_offset_t, vm_offset_t) APPLE_KEXT_OVERRIDE;
    void haltCPU(void) APPLE_KEXT_OVERRIDE;
    void signalCPU(IOCPU *target) APPLE_KEXT_OVERRIDE;
    const OSSymbol *getCPUName(void) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(YukinoCPU, IOCPU);
static YukinoCPU *cpus[MAX_CPUS];
static uint32_t registered;
static uint32_t cpuFailMask;
static uint32_t cpuTimeoutMask;
static int32_t cpuLastErr;

void __attribute__((minsize)) YukinoCPU::debugStatus(uint32_t *totalOut, uint32_t *onlineOut, uint32_t *maskOut,
    uint32_t *failMaskOut, uint32_t *tmoMaskOut, int32_t *lastErrOut)
{
    const ml_topology_info_t *topology = ml_get_topology_info();
    uint32_t total = topology ? topology->num_cpus : 0;
    uint32_t online = 0, mask = 0;
    for (unsigned i = 0; i < total && i < MAX_CPUS; ++i) {
        YukinoCPU *c = __atomic_load_n(&cpus[i], __ATOMIC_ACQUIRE);
        if (c && __atomic_load_n(&c->initialized, __ATOMIC_ACQUIRE)) {
            mask |= (1U << i);
            ++online;
        }
    }
    if (totalOut) *totalOut = total;
    if (onlineOut) *onlineOut = online;
    if (maskOut) *maskOut = mask;
    if (failMaskOut) *failMaskOut = __atomic_load_n(&cpuFailMask, __ATOMIC_ACQUIRE);
    if (tmoMaskOut) *tmoMaskOut = __atomic_load_n(&cpuTimeoutMask, __ATOMIC_ACQUIRE);
    if (lastErrOut) *lastErrOut = __atomic_load_n(&cpuLastErr, __ATOMIC_ACQUIRE);
}

extern "C" void yukino_cpu_debug_status(uint32_t *totalOut, uint32_t *onlineOut, uint32_t *maskOut,
    uint32_t *failMaskOut, uint32_t *tmoMaskOut, int32_t *lastErrOut)
{
    YukinoCPU::debugStatus(totalOut, onlineOut, maskOut, failMaskOut, tmoMaskOut, lastErrOut);
}

static int32_t psci(uint32_t function,uint64_t affinity,uint64_t entry,uint64_t context)
{
    DTEntry chosen;const void *value;unsigned size;uint32_t method=0;
    if(SecureDTLookupEntry(NULL,"/chosen",&chosen)!=kSuccess ||
       SecureDTGetProperty(chosen,"psci-method",&value,&size)!=kSuccess || size!=4)
        panic("YukinoXNU: PSCI conduit missing");
    memcpy(&method,value,4);
    register uint64_t x0 __asm__("x0")=function;
    register uint64_t x1 __asm__("x1")=affinity;
    register uint64_t x2 __asm__("x2")=entry;
    register uint64_t x3 __asm__("x3")=context;
#define PSCI_CALL(instruction) __asm__ volatile(instruction : "+r"(x0),"+r"(x1),"+r"(x2),"+r"(x3) : : \
    "x4","x5","x6","x7","x8","x9","x10","x11","x12","x13","x14","x15","x16","x17","cc","memory")
    if(method==1){PSCI_CALL("smc #0");}
    else if(method==2){PSCI_CALL("hvc #0");}
    else panic("YukinoXNU: invalid PSCI conduit");
#undef PSCI_CALL
    return (int32_t)x0;
}
static int32_t cpu_on(uint64_t affinity,uint64_t entry,uint64_t context)
{return psci(0xc4000003,affinity,entry,context);}
extern "C" int yukino_psci_system(int poweroff)
{return psci(poweroff ? 0x84000008:0x84000009,0,0,0);}

bool YukinoCPU::start(IOService *provider)
{
    const ml_topology_info_t *topology = ml_get_topology_info();

    OSNumber *logical = OSDynamicCast(OSNumber, provider->getProperty("logical-cpu-id"));
    OSData *reg = OSDynamicCast(OSData, provider->getProperty("reg"));
    uint64_t physical = 0;
    if (!logical || !reg || (reg->getLength() != 4 && reg->getLength() != 8)) return false;
    memcpy(&physical, reg->getBytesNoCopy(), reg->getLength());
    if(logical->unsigned32BitValue()>=topology->num_cpus)return false;
    const ml_topology_cpu_t *cpu=&topology->cpus[logical->unsigned32BitValue()];
    if(physical!=cpu->phys_id || topology->num_cpus>MAX_CPUS)return false;
    if (!IOCPU::start(provider)) return false;
    cpuName = OSSymbol::withCStringNoCopy("ARM64 CPU");
    if (!cpuName) return false;
    setCPUNumber(cpu->cpu_id);
    ml_processor_info_t info = {};
    info.cpu_id = reinterpret_cast<cpu_id_t>(this);
    info.phys_id = cpu->phys_id;
    info.log_id = cpu->cpu_id;
    info.cluster_id = cpu->cluster_id;
    info.cluster_type = cpu->cluster_type;
    info.l2_cache_id = cpu->l2_cache_id;
    info.l2_cache_size = cpu->l2_cache_size;
    info.l3_cache_id = cpu->l3_cache_id;
    info.l3_cache_size = cpu->l3_cache_size;
    perfmon_interrupt_handler_func pmi = NULL;
    kern_return_t status = ml_processor_register(&info, &machProcessor, &ipi_handler, &pmi);
    if (status != KERN_SUCCESS || pmi) panic("YukinoXNU: boot CPU registration failed: %d", status);
    registerService();
    __atomic_store_n(&cpus[cpu->cpu_id],this,__ATOMIC_RELEASE);
    __atomic_add_fetch(&registered,1,__ATOMIC_ACQ_REL);
    if(cpu==topology->boot_cpu){
        thread_t thread;
        status=kernel_thread_start(startAll,NULL,&thread);
        if(status!=KERN_SUCCESS)panic("YukinoXNU: CPU startup thread failed: %d",status);
        thread_deallocate(thread);
    }
    return true;
}

void __attribute__((minsize)) YukinoCPU::startAll(void *,wait_result_t)
{
    const ml_topology_info_t *topology=ml_get_topology_info();
    uint64_t deadline;nanoseconds_to_deadline(10*NSEC_PER_SEC,&deadline);
    while(__atomic_load_n(&registered,__ATOMIC_ACQUIRE)!=topology->num_cpus){
        if(mach_absolute_time()>deadline)panic("YukinoXNU: CPU nub registration timeout");
        IOSleep(1);
    }
    /* Phase 1: Bring up boot CPU + little A55 cores (cpu0..3) first for 100% garble-free boot. */
    unsigned boot=topology->boot_cpu->cpu_id;
    unsigned early_limit=topology->num_cpus>4 ? 4:topology->num_cpus;
    for(unsigned pass=0;pass<early_limit;++pass){
        unsigned i=pass==0 ? boot:(pass<=boot ? pass-1:pass);
        YukinoCPU *cpu=__atomic_load_n(&cpus[i],__ATOMIC_ACQUIRE);
        kern_return_t status=processor_start(cpu->machProcessor);
        if(status!=KERN_SUCCESS)panic("YukinoXNU: cpu%u processor_start failed: %d",i,status);
        nanoseconds_to_deadline(5*NSEC_PER_SEC,&deadline);
        while(!__atomic_load_n(&cpu->initialized,__ATOMIC_ACQUIRE) || !yukino_cpu_signal_ready(i)){
            if(mach_absolute_time()>deadline)panic("YukinoXNU: cpu%u startup/SGI timeout",i);
            IOSleep(1);
        }
        IOLog("YukinoXNU: XNU cpu%u affinity=0x%x online, SGI delivered\n",i,topology->cpus[i].phys_id);
    }
    int verify=0;
    if(PE_parse_boot_argn("yukino-irq-test",&verify,sizeof(verify)) && verify){
        for(unsigned i=0;i<early_limit;++i){
            thread_bind(__atomic_load_n(&cpus[i],__ATOMIC_ACQUIRE)->machProcessor);
            thread_block(THREAD_CONTINUE_NULL);
            if(cpu_number()!=(int)i)panic("YukinoXNU: scheduler migration to cpu%u failed",i);
        }
        thread_bind(PROCESSOR_NULL);
        IOLog("YukinoXNU: XNU scheduler visited=%u/%u (early)\n",early_limit,topology->num_cpus);
    }
    ml_cpu_init_completed();
    __atomic_load_n(&cpus[boot],__ATOMIC_ACQUIRE)->cpusRunning();
    IOService::publishResource(gIOAllCPUInitializedKey,kOSBooleanTrue);
    ml_set_max_cpus(topology->max_cpu_id+1);
    IOLog("YukinoXNU: XNU SMP early online=%u/%u\n",early_limit,topology->num_cpus);

    /* Phase 2: After iOS desktop + 18s touch FW load settle, hotplug A78 big cores (cpu4..N-1). */
    if(topology->num_cpus>early_limit){
        IOSleep(22000);
        for(unsigned i=early_limit;i<topology->num_cpus;++i){
            YukinoCPU *cpu=__atomic_load_n(&cpus[i],__ATOMIC_ACQUIRE);
            if(!cpu){
                __atomic_or_fetch(&cpuFailMask,1U<<i,__ATOMIC_RELEASE);
                __atomic_store_n(&cpuLastErr,-19,__ATOMIC_RELEASE);
                continue;
            }
            kern_return_t status=processor_start(cpu->machProcessor);
            if(status!=KERN_SUCCESS){
                __atomic_or_fetch(&cpuFailMask,1U<<i,__ATOMIC_RELEASE);
                __atomic_store_n(&cpuLastErr,(int32_t)status,__ATOMIC_RELEASE);
                IOLog("YukinoXNU: deferred cpu%u processor_start failed: %d\n",i,status);
                continue;
            }
            nanoseconds_to_deadline(5*NSEC_PER_SEC,&deadline);
            bool timed_out=false;
            while(!__atomic_load_n(&cpu->initialized,__ATOMIC_ACQUIRE) || !yukino_cpu_signal_ready(i)){
                if(mach_absolute_time()>deadline){timed_out=true;break;}
                IOSleep(1);
            }
            if(timed_out){
                __atomic_or_fetch(&cpuTimeoutMask,1U<<i,__ATOMIC_RELEASE);
            }
            IOLog("YukinoXNU: XNU deferred cpu%u affinity=0x%x online\n",i,topology->cpus[i].phys_id);
            IOSleep(1000);
        }
        IOLog("YukinoXNU: XNU SMP full online=%u/%u\n",topology->num_cpus,topology->num_cpus);
    }
    thread_terminate(current_thread());
}

void YukinoCPU::free(void) { OSSafeReleaseNULL(cpuName); IOCPU::free(); }
void YukinoCPU::initCPU(bool boot)
{
    if (!boot) panic("YukinoXNU: CPU resume unavailable");
    assert(cpu_number() == (int)getCPUNumber());
    ml_broadcast_cpu_event(CPU_BOOTED,getCPUNumber());
    /* Secondary initCPU runs with IRQs masked; wait for its SGI in startAll. */
    signalCPU(this);
    setCPUState(kIOCPUStateRunning);
    __atomic_store_n(&initialized,1,__ATOMIC_RELEASE);
}

void YukinoCPU::signalCPU(IOCPU *target)
{
    const ml_topology_info_t *topology=ml_get_topology_info();
    unsigned i=target->getCPUNumber();
    if(i>=topology->num_cpus)panic("YukinoXNU: invalid IPI target");
    yukino_send_ipi(topology->cpus[i].phys_id);
}
kern_return_t YukinoCPU::startCPU(vm_offset_t entry,vm_offset_t context)
{
    const ml_topology_info_t *topology=ml_get_topology_info();
    const ml_topology_cpu_t *cpu=&topology->cpus[getCPUNumber()];
    if(entry || context || cpu==topology->boot_cpu || __atomic_load_n(&initialized,__ATOMIC_ACQUIRE))
        panic("YukinoXNU: unsupported CPU restart");
    __asm__ volatile("dsb sy" ::: "memory");
    int32_t status=cpu_on(cpu->phys_id,ml_static_vtop((vm_offset_t)&yukino_secondary_entry),getCPUNumber());
    if(status)panic("YukinoXNU: cpu%u PSCI CPU_ON failed: %d",getCPUNumber(),status);
    return KERN_SUCCESS;
}

void YukinoCPU::quiesceCPU(void) { panic("YukinoXNU: CPU quiesce unavailable"); }
void YukinoCPU::haltCPU(void) { panic("YukinoXNU: CPU halt unavailable"); }
const OSSymbol *YukinoCPU::getCPUName(void) { return cpuName; }
