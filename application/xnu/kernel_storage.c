/* Native XNU BSD block adapter. Protocol engines remain in their own modules. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/buf.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/uio.h>
#include <miscfs/devfs/devfs.h>
#include <kern/locks.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <lk/block_queue.h>
#include <vm/pmap.h>
#include <vm/vm_kern.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <libkern/libkern.h>
#include <lk/virtio_block.h>
#include <lk/ufs.h>
#include <lk/block_cache.h>
#include <lk/xnu_storage.h>
#include <arm/caches_internal.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

extern vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
extern ppnum_t pmap_find_phys(pmap_t, addr64_t);
void yukino_storage_probe(void);
int yukino_storage_rootdev(dev_t *);

static struct {
    vm_offset_t regs, allocation;
    vm_offset_t read_cache_memory, merge_memory;
    struct lk_block_queue queue;
    int queued;
    struct lk_block_cache read_cache;
    struct lk_virtio_block virtio;
    struct lk_ufs_host ufs;
    struct lk_ufs_device_info ufs_info;
    struct lk_ufs_device units[8];
    struct lk_block source;
    lk_u64 partition_first;
    struct lk_block disk;
    uint32_t sector;
    int bmajor, cmajor, initialized, error, root_rw, statistics;
    uint64_t io_bytes[2], io_us[2], io_calls[2], io_errors, queue_us;
    uint32_t ufs_rx_gear, ufs_tx_gear, ufs_rx_lanes, ufs_tx_lanes, ufs_pwr_mode, ufs_flags;
    dev_t device;
    _Alignas(64) unsigned char scratch[8192];
} storage;
static LCK_GRP_DECLARE(storage_group,"yukino-storage");
static LCK_MTX_DECLARE(storage_lock,&storage_group);
static LCK_MTX_DECLARE(queue_lock,&storage_group);
struct flush_waiter {int done,error;};

int yukino_storage_partition_open(const char *name,struct lk_native_partition *out)
{
    if(!name || !out)return LK_BLOCK_INVALID;
    *out=(struct lk_native_partition){0};
    lck_mtx_lock(&storage_lock);
    int e=LK_BLOCK_NOT_FOUND;
    if(storage.initialized && !storage.error && storage.source.read){
        struct lk_gpt_partition p;
        e=lk_gpt_find(&storage.source,name,storage.scratch,sizeof(storage.scratch),&p);
        if(!e){
            if(!p.count || p.first>storage.source.count || p.count>storage.source.count-p.first ||
               p.count>~(lk_u64)0/storage.source.size)e=LK_BLOCK_INVALID;
            else *out=(struct lk_native_partition){p.first,p.count,p.count*storage.source.size,storage.source.size};
        }
    }
    lck_mtx_unlock(&storage_lock);return e;
}
int yukino_storage_partition_read(void *context,lk_u64 offset,unsigned bytes,void *out)
{
    const struct lk_native_partition *p=context;
    if(!p || !out || !bytes || bytes>65536 || offset>p->bytes || bytes>p->bytes-offset)return LK_BLOCK_INVALID;
    lck_mtx_lock(&storage_lock);
    int e=LK_BLOCK_INVALID;
    if(storage.initialized && !storage.error && storage.source.read && p->block_size==storage.source.size &&
       p->count && p->first<=storage.source.count && p->count<=storage.source.count-p->first &&
       p->count<=~(lk_u64)0/p->block_size && p->bytes==p->count*p->block_size &&
       p->first<=~(lk_u64)0/p->block_size && offset<=~(lk_u64)0-p->first*p->block_size)
        e=lk_block_read_bytes(&storage.source,p->first*p->block_size+offset,bytes,out,storage.scratch,sizeof(storage.scratch));
    lck_mtx_unlock(&storage_lock);return e;
}

static int native_error(int error)
{
    switch (error) {
    case 0: return 0;
    case LK_BLOCK_INVALID: return EINVAL;
    case LK_BLOCK_TIMEOUT: return ETIMEDOUT;
    case LK_BLOCK_UNSUPPORTED: return ENOTSUP;
    case LK_BLOCK_BUSY: return EBUSY;
    case LK_BLOCK_READ_ONLY: return EROFS;
    case LK_BLOCK_NOT_FOUND: return ENOENT;
    default: return EIO;
    }
}
static uint32_t mmio_read(void *context, uint32_t offset)
{ (void)context; return *(volatile uint32_t *)(storage.regs+offset); }
static void mmio_write(void *context, uint32_t offset, uint32_t value)
{
    (void)context;
    __asm__ volatile("dmb oshst" ::: "memory");
    *(volatile uint32_t *)(storage.regs+offset)=value;
    __asm__ volatile("dsb osh" ::: "memory");
}
static lk_u64 time_us(void *context)
{
    (void)context;
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(),&ns);
    return ns/1000;
}
static void coherent_sync(void *context, lk_u32 offset, lk_u32 size, int cpu)
{
    (void)context; (void)offset; (void)size; (void)cpu;
    /* QEMU virtio DMA is coherent; never used for a physical UFS controller. */
    __asm__ volatile("dsb sy" ::: "memory");
}
static void ufs_sync(void *context, lk_u32 offset, lk_u32 size, int cpu)
{
    (void)context;
    if(offset>LK_UFS_DMA_BYTES || size>LK_UFS_DMA_BYTES-offset)
        panic("YukinoXNU: UFS cache range outside owned allocation");
    /* The whole allocation, including partial edge cache lines, is exclusively
     * owned by this serialized queue. CPU never writes it while DMA runs.
     * Publish CPU writes with CVAC; after completion discard stale CPU lines
     * with IVAC. CIVAC after device writes needlessly writes back old data. */
    uint64_t ctr=__builtin_arm_rsr64("CTR_EL0");
    uintptr_t line=4ULL<<((ctr>>16)&15),begin=(storage.allocation+offset)&~(line-1);
    uintptr_t end=storage.allocation+offset+size;
    for(uintptr_t at=begin;size && at<end;at+=line){
        if(cpu)__asm__ volatile("dc ivac, %0" :: "r"(at):"memory");
        else __asm__ volatile("dc cvac, %0" :: "r"(at):"memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
static lk_u64 direct_physical(void *context,const void *buffer)
{
    (void)context;vm_offset_t address=(vm_offset_t)buffer;
    ppnum_t page=pmap_find_phys(kernel_pmap,address);
    return page ? ptoa_64(page)+(address&PAGE_MASK):0;
}
static void direct_sync(void *context,void *buffer,lk_u32 size,int cpu)
{
    (void)context;
    uintptr_t line=4ULL<<((__builtin_arm_rsr64("CTR_EL0")>>16)&15);
    uintptr_t begin=(uintptr_t)buffer,end=begin+size;
    /* Planner accepts only fully owned edge lines. BSD owns the pinned
     * buffer pages through biodone; buf_map supplies their kernel VA. No bounce copy or speculative unaligned DMA. */
    for(uintptr_t at=begin;at<end;at+=line){
        if(cpu)__asm__ volatile("dc ivac, %0" :: "r"(at):"memory");
        else __asm__ volatile("dc cvac, %0" :: "r"(at):"memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
static int partition_read(void *context,lk_u64 lba,lk_u32 count,void *out)
{
    (void)context;
    if (lba>storage.disk.count || count>storage.disk.count-lba) return LK_BLOCK_INVALID;
    return storage.source.read(storage.source.context,storage.partition_first+lba,count,out);
}
static int partition_write(void *context,lk_u64 lba,lk_u32 count,const void *input)
{
    (void)context;
    if(!storage.source.write)return LK_BLOCK_READ_ONLY;
    if(lba>storage.disk.count || count>storage.disk.count-lba)return LK_BLOCK_INVALID;
    return storage.source.write(storage.source.context,storage.partition_first+lba,count,input);
}
static int partition_flush(void *context)
{
    (void)context;
    return storage.source.flush ? storage.source.flush(storage.source.context):LK_BLOCK_READ_ONLY;
}
static lk_u64 platform_map(lk_u64 address,lk_u64 size)
{ return ml_io_map(address,size); }
static void report_ufs_link(const struct lk_dma_io *io,const struct lk_ufs_link_state *link,int error)
{
    struct lk_ufs_snapshot h;lk_ufs_snapshot(io,&h);
    printf("YukinoXNU: UFS link status=%d stage=%u reset=%d IP=0x%x probe=0x%x/0x%x\n",
        error,link->stage,link->restarted,link->ip_version,link->probe_before,link->probe_after);
    printf("YukinoXNU: UFS refclk=0x%x/0x%x gates=0x%x/0x%x firmware=0x%x result=0x%llx\n",
        link->refclk_before,link->refclk_after,link->clock_ao,link->clock_pdn,
        link->firmware_command,link->firmware_result);
    for(unsigned i=0;i<link->startup_count;++i)
        printf("YukinoXNU: UFS startup%u result=0x%x HCS=0x%x probe=0x%x\n",
            i+1,link->startup_result[i],link->startup_status[i],link->startup_probe[i]);
    if(!error)return;
    printf("YukinoXNU: UFS UIC cmd=0x%x arg=0x%x result=0x%x IS=0x%x HCS=0x%x DBR=0x%x\n",
        link->uic.command,link->uic.argument,link->uic.result,h.interrupts,h.status,h.doorbell);
    printf("YukinoXNU: UFS UIC PA=0x%x DL=0x%x NL=0x%x TL=0x%x DME=0x%x\n",
        link->uic.errors[0] ? link->uic.errors[0]:h.uic[0],
        link->uic.errors[1] ? link->uic.errors[1]:h.uic[1],
        link->uic.errors[2] ? link->uic.errors[2]:h.uic[2],
        link->uic.errors[3] ? link->uic.errors[3]:h.uic[3],
        link->uic.errors[4] ? link->uic.errors[4]:h.uic[4]);
}
static void report_gpt(const char *copy,const struct lk_gpt_check *c)
{
    if(!c->stage)return;
    printf("YukinoXNU: GPT %s status=%d stage=%s header=%llu signature=0x%llx\n",
        copy,c->error,c->stage,c->header,c->signature);
    printf("YukinoXNU: GPT revision=0x%x bytes=%u reserved=0x%x current=%llu alternate=%llu usable=%llu..%llu\n",
        c->revision,c->header_size,c->reserved,c->current,c->alternate,c->first,c->last);
    printf("YukinoXNU: GPT table=%llu entries=%u x %u CRC=0x%x/0x%x entry=%u range=%llu..%llu\n",
        c->table,c->entries,c->entry_size,c->crc_expected,c->crc_actual,
        c->entry_index,c->entry_first,c->entry_last);
}
static int scan_ufs(const struct lk_dma_io *io,unsigned *available)
{
    char wanted[64]={0};
    PE_parse_boot_argn("yukino-root-partition",wanted,sizeof(wanted));
    int error;unsigned matches=0;*available=0;
    for (unsigned lun=0;lun<8;++lun) {
        if(!(storage.ufs_info.enabled_luns&(1U<<lun)))continue;
        struct lk_block disk;
        error=lk_ufs_device_open(&storage.ufs,lun,&storage.units[lun],&disk);
        if (error) {
            printf("YukinoXNU: UFS LUN%u status=%d OCS=%u SCSI=%u sense=%u/%u/%u\n",lun,error,
                storage.ufs.ocs,storage.ufs.scsi_status,storage.ufs.sense_key,storage.ufs.asc,storage.ufs.ascq);
            printf("YukinoXNU: UFS CDB=0x%x response=0x%x header1=0x%x header2=0x%x retries=%u sense_format=0x%x valid=%u bytes=%u source=%s\n",
                storage.ufs.opcode,storage.ufs.response_code,storage.ufs.response_word1,
                storage.ufs.response_word2,storage.ufs.retries,storage.ufs.sense_format,
                storage.ufs.sense_valid,storage.ufs.sense_length,
                storage.ufs.sense_from_request ? "request-sense":"response");
            if(storage.ufs.sense_length){
                printf("YukinoXNU: UFS sense raw:");
                for(unsigned i=0;i<storage.ufs.sense_length;++i)printf(" %02x",storage.ufs.sense[i]);
                printf("\n");
            }
            if (!storage.ufs.ready) {
                struct lk_ufs_snapshot failed;
                lk_ufs_snapshot(io,&failed);
                printf("YukinoXNU: UFS failed stage=%u DMA=0x%llx list=0x%llx RUN=0x%x\n",
                    storage.ufs.stage,io->physical,(uint64_t)failed.list_high<<32|failed.list_low,failed.running);
                printf("YukinoXNU: UFS HCS=0x%x IS=0x%x DBR=0x%x AHIT=0x%x response=0x%x\n",
                    failed.status,failed.interrupts,failed.doorbell,failed.ahit,storage.ufs.response);
                printf("YukinoXNU: UFS UIC PA=0x%x DL=0x%x NL=0x%x TL=0x%x DME=0x%x\n",
                    failed.uic[0],failed.uic[1],failed.uic[2],failed.uic[3],failed.uic[4]);
                return error;
            }
            continue;
        }
        ++*available;
        printf("YukinoXNU: UFS LUN%u blocks=%llu block_size=%u MiB=%llu read-only\n",lun,
            disk.count,disk.size,disk.count*disk.size>>20);
        if (!wanted[0]) continue;
        struct lk_gpt_partition partition;
        struct lk_gpt_report report;
        error=lk_gpt_find_report(&disk,wanted,storage.scratch,sizeof(storage.scratch),&partition,&report);
        if (error==LK_BLOCK_NOT_FOUND) {
            if(report.primary.table_valid || report.backup.table_valid)
                printf("YukinoXNU: UFS LUN%u valid GPT has no partition=%s\n",lun,wanted);
            continue;
        }
        if (error) {
            printf("YukinoXNU: UFS LUN%u GPT partition=%s status=%d\n",lun,wanted,error);
            report_gpt("primary",&report.primary);report_gpt("backup",&report.backup);
            if(error==LK_BLOCK_IO || error==LK_BLOCK_TIMEOUT)
                printf("YukinoXNU: GPT read CDB=0x%x OCS=%u SCSI=%u sense=%u/%u/%u\n",
                    storage.ufs.opcode,storage.ufs.ocs,storage.ufs.scsi_status,
                    storage.ufs.sense_key,storage.ufs.asc,storage.ufs.ascq);
            return error;
        }
        if (matches++) return LK_BLOCK_INVALID;
        printf("YukinoXNU: UFS LUN%u partition=%s first=%llu blocks=%llu GPT=%s\n",lun,wanted,
            partition.first,partition.count,report.used_backup ? "backup":"primary");
        storage.source=disk; storage.partition_first=partition.first;
        storage.disk=(struct lk_block){NULL,partition.count,disk.size,partition_read,NULL,NULL};
    }
    if (!wanted[0]) printf("YukinoXNU: UFS probe complete; no root partition selected\n");
    if(matches!=1)return LK_BLOCK_NOT_FOUND;
    if(storage.root_rw){
        int error=lk_ufs_device_enable_writes(storage.source.context,&storage.source,
            storage.partition_first,storage.disk.count);
        if(error)return error;
        storage.disk.write=partition_write;storage.disk.flush=partition_flush;
        printf("YukinoXNU: UFS write window armed for GPT partition=%s only\n",wanted);
    }
    return 0;
}
static int initialize_ufs(DTEntry node,const char *compatible,const uint64_t reg[2],struct lk_dma_io *io)
{
    uint32_t mode=0,read_only=0;
    const void *value; unsigned size;
    /* Writes require both a compiled device partition identity and an explicit
     * root-rw boot profile; only the verified GPT interval can be armed. */
    if (SecureDTGetProperty(node,"read-only",&value,&size)!=kSuccess || size!=4) return EINVAL;
    memcpy(&read_only,value,4);if(read_only>1)return EINVAL;
    int writable=0;char wanted[64]={0};
    PE_parse_boot_argn("yukino-root-rw",&writable,sizeof(writable));
    if(writable==1){
        PE_parse_boot_argn("yukino-root-partition",wanted,sizeof(wanted));
        if(read_only || !wanted[0] || SecureDTGetProperty(node,"root-partition",&value,&size)!=kSuccess ||
           size!=strlen(wanted)+1 || memcmp(value,wanted,size))return EROFS;
        storage.root_rw=1;
    }
    int error=lk_xnu_platform_ufs(compatible,reg[0],reg[1],io,&mode);
    struct lk_ufs_snapshot status;
    lk_ufs_snapshot(io,&status);
    printf("YukinoXNU: UFS ver=0x%x cap=0x%x HCE=0x%x HCS=0x%x DBR=0x%x TMR=0x%x MCQ=0x%x\n",
        status.version,status.cap,status.enable,status.status,status.doorbell,status.task_doorbell,mode);
    if (error) {
        printf("YukinoXNU: UFS inherited queue mode refused status=%d (no takeover)\n",error);
        return native_error(error);
    }
    io->sync=ufs_sync;
    struct lk_ufs_link_state link={0};
    /* Normal source-defined cold probe, then at most one recovery.
     * Recovery may abort only the slot whose DMA/list we own. */
    for(unsigned attempt=0;attempt<2;++attempt){
        error=lk_xnu_platform_ufs_prepare(io,platform_map,&link,attempt ? LK_UFS_RECOVER:LK_UFS_COLD);
        report_ufs_link(io,&link,error);
        if(!error)error=lk_ufs_open_inherited(&storage.ufs,io);
        if(!error)error=lk_ufs_nop(&storage.ufs);
        if(!error && link.restarted)error=lk_ufs_device_init(&storage.ufs);
        if(!error)error=lk_ufs_read_device_info(&storage.ufs,&storage.ufs_info);
        int gear=5; /* Negotiated minimum of host, peer and this ceiling. */
        PE_parse_boot_argn("yukino-ufs-gear",&gear,sizeof(gear));
        if(gear<0 || gear>5)return EINVAL;
        if(!error && !attempt && gear){
            struct lk_ufs_power_state power;
            error=lk_xnu_platform_ufs_power(io,&power,(unsigned)gear);
            storage.ufs_rx_gear=power.rx_gear;
            storage.ufs_tx_gear=power.tx_gear;
            storage.ufs_rx_lanes=power.rx_lanes;
            storage.ufs_tx_lanes=power.tx_lanes;
            storage.ufs_pwr_mode=power.mode;
            printf("YukinoXNU: UFS power status=%d stage=%u mode=0x%x->0x%x RX=G%ux%u TX=G%ux%u HS-series=%u\n",
                error,power.stage,power.before,power.mode,power.rx_gear,power.rx_lanes,
                power.tx_gear,power.tx_lanes,power.hs_series);
            if(error==LK_BLOCK_UNSUPPORTED && !power.changed)error=0;
        }
        if(!error){
            printf("YukinoXNU: UFS device spec=0x%x manufacturer=0x%x LUs=%u enabled=0x%x\n",
                storage.ufs_info.spec_version,storage.ufs_info.manufacturer,
                storage.ufs_info.lun_count,storage.ufs_info.enabled_luns);
            unsigned available;
            error=scan_ufs(io,&available);
            if(!error || storage.ufs.ready)
                return native_error(error);
        }
        printf("YukinoXNU: UFS handshake status=%d host_stage=%u OCS=%u response=0x%x\n",
            error,storage.ufs.stage,storage.ufs.ocs,storage.ufs.response);
        report_ufs_link(io,&link,error);
        if(error==LK_BLOCK_BUSY || error==LK_BLOCK_INVALID || attempt)return native_error(error);
        printf("YukinoXNU: UFS restarting controller and link once\n");
    }
    return native_error(error);
}

static int open_disk(__unused dev_t dev, int flags, __unused int kind, __unused struct proc *p)
{ return !storage.initialized || storage.error ? ENXIO : (flags&FWRITE) && !storage.disk.write ? EROFS:0; }
static int close_disk(__unused dev_t dev, __unused int flags, __unused int kind, __unused struct proc *p)
{ return 0; }
static void complete(buf_t bp,int error)
{
    if(error)buf_seterror(bp,error);else buf_setresid(bp,0);
    buf_biodone(bp);
}
static int transfer(lk_u64 offset,lk_u32 count,void *pointer,unsigned operation)
{
    if(operation==LK_BLOCK_FLUSH)
        return storage.disk.flush ? storage.disk.flush(storage.disk.context):LK_BLOCK_UNSUPPORTED;
    if(operation==LK_BLOCK_READ)
        return lk_block_read_bytes(&storage.disk,offset,count,pointer,storage.scratch,sizeof(storage.scratch));
    return storage.disk.write ? lk_block_write_bytes(&storage.disk,offset,count,pointer,
        storage.scratch,sizeof(storage.scratch)):LK_BLOCK_READ_ONLY;
}
static void execute(struct lk_block_request *requests,unsigned count)
{
    caddr_t pointers[LK_BLOCK_QUEUE_BATCH]={0};unsigned bytes=0,mapped=0;
    int error=0;unsigned operation=requests[0].operation;
    if(operation!=LK_BLOCK_FLUSH){
        for(;mapped<count;++mapped){
            if(buf_map((buf_t)requests[mapped].token,&pointers[mapped])){error=EIO;break;}
            bytes+=requests[mapped].bytes;
        }
        if(error)goto done;
        if(count>1 && operation==LK_BLOCK_WRITE){
            unsigned at=0;for(unsigned i=0;i<count;++i){
                memcpy((void *)(storage.merge_memory+at),pointers[i],requests[i].bytes);at+=requests[i].bytes;
            }
        }
    }
    uint64_t queued=storage.statistics ? time_us(NULL):0;
    lck_mtx_lock(&storage_lock);
    uint64_t started=storage.statistics ? time_us(NULL):0;
    error=transfer(requests[0].offset,bytes,count>1 ? (void *)storage.merge_memory:pointers[0],operation);
    if(storage.ufs.direct_active)
        panic("YukinoXNU: UFS DMA could not be stopped; refusing to recycle a live BSD buffer");
    /* Counters remain opt-in for debuggers; never print throughput at boot. */
    if(storage.statistics && operation!=LK_BLOCK_FLUSH){
        storage.queue_us+=started-queued;++storage.io_calls[operation];
        storage.io_us[operation]+=time_us(NULL)-started;
        if(!error)storage.io_bytes[operation]+=bytes;else ++storage.io_errors;
    }
    lck_mtx_unlock(&storage_lock);error=native_error(error);
    if(!error && count>1 && operation==LK_BLOCK_READ){
        unsigned at=0;for(unsigned i=0;i<count;++i){
            memcpy(pointers[i],(const void *)(storage.merge_memory+at),requests[i].bytes);at+=requests[i].bytes;
        }
    }
done:
    for(unsigned i=0;i<mapped;++i)buf_unmap((buf_t)requests[i].token);
    if(operation==LK_BLOCK_FLUSH){
        struct flush_waiter *wait=requests[0].token;
        lck_mtx_lock(&queue_lock);wait->error=error;wait->done=1;
        thread_wakeup((event_t)wait);lck_mtx_unlock(&queue_lock);
    }else for(unsigned i=0;i<count;++i)complete((buf_t)requests[i].token,error);
}
static void storage_worker(__unused void *argument,__unused wait_result_t result)
{
    for(;;){
        struct lk_block_request requests[LK_BLOCK_QUEUE_BATCH];
        lck_mtx_lock(&queue_lock);
        while(!storage.queue.count)
            lck_mtx_sleep(&queue_lock,LCK_SLEEP_DEFAULT,(event_t)&storage.queue,THREAD_UNINT);
        unsigned count=lk_block_queue_take(&storage.queue,requests,storage.merge_memory ? LK_BLOCK_QUEUE_BATCH:1);
        thread_wakeup((event_t)&storage.queue.count);lck_mtx_unlock(&queue_lock);
        execute(requests,count);
    }
}
static void queue_request(const struct lk_block_request *r)
{
    lck_mtx_lock(&queue_lock);
    while(storage.queue.count==LK_BLOCK_QUEUE_DEPTH)
        lck_mtx_sleep(&queue_lock,LCK_SLEEP_DEFAULT,(event_t)&storage.queue.count,THREAD_UNINT);
    if(lk_block_queue_push(&storage.queue,r))panic("YukinoXNU: invalid block queue request");
    thread_wakeup((event_t)&storage.queue);lck_mtx_unlock(&queue_lock);
}
static void strategy(buf_t bp)
{
    uint32_t count=buf_count(bp),sector=storage.sector;
    uint64_t total=storage.disk.count*storage.disk.size,block=(uint64_t)buf_blkno(bp);
    buf_setresid(bp,count);
    if(buf_blkno(bp)<0 || block>UINT64_MAX/sector || count>LK_BLOCK_QUEUE_BYTES){complete(bp,EINVAL);return;}
    uint64_t offset=block*sector;
    if(offset>total || count>total-offset){complete(bp,EINVAL);return;}
    if(!count){complete(bp,0);return;}
    struct lk_block_request request={offset,count,(buf_flags(bp)&B_READ) ? LK_BLOCK_READ:LK_BLOCK_WRITE,bp};
    if(storage.queued)queue_request(&request);else execute(&request,1);
}
static int synchronize(void)
{
    if(!storage.disk.flush)return ENOTSUP;
    if(!storage.queued){
        lck_mtx_lock(&storage_lock);int error=storage.disk.flush(storage.disk.context);
        lck_mtx_unlock(&storage_lock);return native_error(error);
    }
    struct flush_waiter wait={0};
    const struct lk_block_request request={0,0,LK_BLOCK_FLUSH,&wait};queue_request(&request);
    lck_mtx_lock(&queue_lock);
    while(!wait.done)lck_mtx_sleep(&queue_lock,LCK_SLEEP_DEFAULT,(event_t)&wait,THREAD_UNINT);
    lck_mtx_unlock(&queue_lock);return wait.error;
}
/* Opt-in virtio fixture: exercise the real worker, BSD buffer mapping,
 * completion, merging, ambiguous failures and flush wakeups against RAM.
 * The actual disk and physical UFS controller are never touched by the test. */
struct queue_fixture {unsigned char *data;unsigned reads,writes,flushes,fail_write;};
static int fixture_read(void *context,lk_u64 lba,lk_u32 blocks,void *out)
{
    struct queue_fixture *f=context;if(lba>1024 || blocks>1024-lba)return LK_BLOCK_INVALID;
    ++f->reads;memcpy(out,f->data+lba*512,blocks*512);return 0;
}
static int fixture_write(void *context,lk_u64 lba,lk_u32 blocks,const void *in)
{
    struct queue_fixture *f=context;if(lba>1024 || blocks>1024-lba)return LK_BLOCK_INVALID;
    ++f->writes;memcpy(f->data+lba*512,in,blocks*512);
    if(f->fail_write){--f->fail_write;return LK_BLOCK_IO;}return 0;
}
static int fixture_flush(void *context){++((struct queue_fixture *)context)->flushes;return 0;}
static void queue_selftest(void)
{
    vm_offset_t memory=0;
    if(!storage.queued || !storage.merge_memory ||
       kmem_alloc(kernel_map,&memory,0x100000,KMA_DATA|KMA_ZERO,VM_KERN_MEMORY_IOKIT)!=KERN_SUCCESS)
        panic("block queue fixture allocation failed");
    struct lk_block saved=storage.disk;
    struct queue_fixture fixture={.data=(void *)memory};
    storage.disk=(struct lk_block){&fixture,1024,512,fixture_read,fixture_write,fixture_flush};
    for(unsigned round=0;round<4;++round){
        buf_t buffers[128];unsigned op=round&1 ? LK_BLOCK_READ:LK_BLOCK_WRITE;
        if(round==2)fixture.fail_write=1;
        for(unsigned i=0;i<128;++i){
            buffers[i]=buf_alloc(NULL);if(!buffers[i])panic("block queue fixture buf_alloc failed");
            buf_setcount(buffers[i],4096);buf_setresid(buffers[i],4096);
            buf_setdataptr(buffers[i],memory+0x80000+i*4096);
            if(op==LK_BLOCK_READ)buf_setflags(buffers[i],B_READ);
            else memset((void *)(memory+0x80000+i*4096),(int)(i+round),4096);
        }
        /* Fill an existing queue in one critical section, without teaching the
         * production worker any artificial batching delay. */
        lck_mtx_lock(&queue_lock);
        for(unsigned i=0;i<128;++i){
            struct lk_block_request r={(lk_u64)i*4096,4096,op,buffers[i]};
            if(lk_block_queue_push(&storage.queue,&r))panic("block queue fixture push failed");
        }
        thread_wakeup((event_t)&storage.queue);lck_mtx_unlock(&queue_lock);
        if(op==LK_BLOCK_WRITE && synchronize())panic("block queue fixture flush failed");
        for(unsigned i=0;i<128;++i){
            int error=buf_biowait(buffers[i]);
            if(error!=(round==2 && i<16 ? EIO:0))panic("block queue fixture completion error %u/%u/%d",round,i,error);
            if(op==LK_BLOCK_READ && memcmp((void *)(memory+i*4096),(void *)(memory+0x80000+i*4096),4096))
                panic("block queue fixture data mismatch");
            buf_free(buffers[i]);
        }
    }
    if(fixture.reads!=16 || fixture.writes!=16 || fixture.flushes!=2)
        panic("block queue fixture merge/fence counts %u/%u/%u",fixture.reads,fixture.writes,fixture.flushes);
    storage.disk=saved;kmem_free(kernel_map,memory,0x100000);
    printf("YukinoXNU: block FIFO native selftest PASS 512 BSD buffers, 16 read/16 write commands, full-flush fences, ambiguous completion (RAM only)\n");
}
static int ioctl_disk(__unused dev_t dev, u_long cmd, caddr_t data, __unused int flags,
                      __unused struct proc *p, int character)
{
    uint32_t *small=(void *)data;
    uint64_t *large=(void *)data;
    switch (cmd) {
    case DKIOCGETBLOCKSIZE: *small=storage.sector; return 0;
    case DKIOCSETBLOCKSIZE:
        if (character || *small<512 || *small>4096 || (*small&(*small-1))) return EINVAL;
        storage.sector=*small; return 0;
    case DKIOCGETPHYSICALBLOCKSIZE: *small=storage.disk.size; return 0;
    case DKIOCGETBLOCKCOUNT: *large=storage.disk.count*storage.disk.size/storage.sector; return 0;
    case DKIOCISWRITABLE: *small=storage.disk.write!=NULL; return 0;
    case DKIOCGETMAXBLOCKCOUNTREAD:
    case DKIOCGETMAXBLOCKCOUNTWRITE: *large=0x100000/storage.sector; return 0;
    case DKIOCGETMAXSEGMENTCOUNTREAD:
    case DKIOCGETMAXSEGMENTCOUNTWRITE: *large=1; return 0;
    case DKIOCGETFEATURES: *small=0; return 0; /* full flush; no FUA/UNMAP claim */
    case DKIOCSYNCHRONIZE: {
        const dk_synchronize_t *request=(const void *)data;
        uint64_t capacity=storage.disk.count*storage.disk.size;
        if((request->options & ~DK_SYNCHRONIZE_OPTION_BARRIER) ||
           request->offset>capacity || request->length>capacity-request->offset)return EINVAL;
        /* Full persistence is stronger than a range/barrier-only request. */
        return synchronize();
    }
    case DKIOCSYNCHRONIZECACHE: return synchronize();
    default: return ENOTTY;
    }
}
static int bioctl(dev_t d,u_long c,caddr_t a,int f,struct proc *p) { return ioctl_disk(d,c,a,f,p,0); }
static int cioctl(dev_t d,u_long c,caddr_t a,int f,struct proc *p) { return ioctl_disk(d,c,a,f,p,1); }
static int psize(__unused dev_t d)
{ return storage.error ? -1 : (int)MIN(storage.disk.count*storage.disk.size/storage.sector,INT_MAX); }
static int read_disk(dev_t d,struct uio *u,__unused int f)
{ return physio(strategy,NULL,d,B_READ,minphys,u,(int)storage.sector); }
static int write_disk(dev_t d,struct uio *u,__unused int f)
{ return storage.disk.write ? physio(strategy,NULL,d,B_WRITE,minphys,u,(int)storage.sector):EROFS; }
static const struct bdevsw bops={.d_open=open_disk,.d_close=close_disk,.d_strategy=strategy,
    .d_ioctl=bioctl,.d_dump=eno_dump,.d_psize=psize,.d_type=D_DISK};
static const struct cdevsw cops={.d_open=open_disk,.d_close=close_disk,.d_read=read_disk,
    .d_write=write_disk,.d_ioctl=cioctl,.d_stop=eno_stop,.d_reset=eno_reset,.d_select=eno_select,
    .d_mmap=eno_mmap,.d_strategy=eno_strat,.d_reserved_1=eno_getc,.d_reserved_2=eno_putc,.d_type=D_DISK};

static int initialize(void)
{
    if(!storage.initialized){
        int stats=0;
        storage.statistics=PE_parse_boot_argn("yukino-storage-stats",&stats,sizeof(stats)) && stats==1;
    }
    if (storage.initialized) return storage.error;
    storage.initialized=1; storage.error=ENXIO; storage.sector=512;
    DTEntry node;
    const void *value;
    unsigned size;
    uint64_t reg[2];
    if (SecureDTLookupEntry(NULL,"/yukino-storage",&node)!=kSuccess ||
        SecureDTGetProperty(node,"compatible",&value,&size)!=kSuccess || !size || size>64 ||
        ((const char *)value)[size-1]!=0) return ENXIO;
    char compatible[64]; memcpy(compatible,value,size);
    bool virtio=!strcmp(compatible,"qemu,virtio-blk-mmio");
    if (SecureDTGetProperty(node,"reg",&value,&size)!=kSuccess || size!=sizeof(reg)) return ENXIO;
    memcpy(reg,value,sizeof(reg));
    /* This backend is an explicit QEMU model, never an MT6985 address guess. */
    if (virtio && (reg[0]!=0x0a000000 || reg[1]!=0x4000)) return EINVAL;
    if (!virtio) {
        /* Resource admissibility is SoC-owned. No MMIO is accessed here until
         * the platform accepts the exact resource and protocol identity. */
        if (lk_xnu_platform_ufs_resource(compatible,reg[0],reg[1]))
            return ENXIO;
    }
    storage.regs=ml_io_map(reg[0],reg[1]);
    if (!storage.regs) return ENOMEM;
    vm_offset_t base=storage.regs, selected=virtio ? 0:storage.regs;
    for (unsigned i=0;virtio && i<32;++i) {
        storage.regs=base+i*0x200;
        if (mmio_read(NULL,0)==0x74726976 && mmio_read(NULL,8)==2) {
            if (selected) return EINVAL;
            selected=storage.regs;
        }
    }
    if (!selected) return ENXIO;
    storage.regs=selected;
    if (kmem_alloc_contig(kernel_map,&storage.allocation,LK_VIRTIO_DMA_BYTES,PAGE_MASK,0,0,
        KMA_DATA|KMA_ZERO|KMA_PERMANENT,VM_KERN_MEMORY_IOKIT)!=KERN_SUCCESS) return ENOMEM;
    ppnum_t pn=pmap_find_phys(kernel_pmap,storage.allocation);
    if (!pn) return ENOMEM;
    struct lk_dma_io io={NULL,mmio_read,mmio_write,time_us,coherent_sync,
        (void *)storage.allocation,ptoa_64(pn),LK_VIRTIO_DMA_BYTES};
    int error;
    if (virtio) error=native_error(lk_virtio_block_open(&storage.virtio,&io,&storage.disk));
    else error=initialize_ufs(node,compatible,reg,&io);
    if (error) return error;
    int direct=1;PE_parse_boot_argn("yukino-ufs-direct",&direct,sizeof(direct));
    if(!virtio && direct==1){
        storage.ufs.direct.physical=direct_physical;
        storage.ufs.direct.sync=direct_sync;
        storage.ufs.direct.page_size=(lk_u32)page_size;
        storage.ufs.direct.cache_line=4U<<((__builtin_arm_rsr64("CTR_EL0")>>16)&15);
        storage.ufs_flags|=1U;
        printf("YukinoXNU: UFS pinned scatter/gather DMA enabled (unaligned requests use bounce)\n");
    }
    if(!virtio && (storage.ufs.snapshot.cap & (1U<<24)))storage.ufs_flags|=8U;
    int read_cache=1;
    PE_parse_boot_argn("yukino-read-cache",&read_cache,sizeof(read_cache));
    if(read_cache && (!virtio || read_cache==2) && kmem_alloc(kernel_map,&storage.read_cache_memory,LK_BLOCK_CACHE_BYTES,
            KMA_DATA|KMA_PERMANENT,VM_KERN_MEMORY_IOKIT)==KERN_SUCCESS){
        error=lk_block_cache_open(&storage.read_cache,&storage.disk,(void *)storage.read_cache_memory,LK_BLOCK_CACHE_BYTES);
        if(error)return native_error(error);
        storage.ufs_flags|=4U;
        printf("YukinoXNU: block read cache %u KiB, 4-way LRU, synchronous writes\n",LK_BLOCK_CACHE_BYTES/1024);
    }
    /* The merged worker is experimental: a PID1 smoke test does not cover
     * clustered UPL mapping and completion paths used by the iOS shared cache.
     * Keep the proven synchronous physical-root path unless explicitly opted in. */
    int queued=0;PE_parse_boot_argn("yukino-storage-queue",&queued,sizeof(queued));
    if(queued){
        (void)kmem_alloc(kernel_map,&storage.merge_memory,LK_BLOCK_QUEUE_BYTES,
            KMA_DATA|KMA_PERMANENT,VM_KERN_MEMORY_IOKIT);
        thread_t worker;
        if(kernel_thread_start(storage_worker,NULL,&worker)==KERN_SUCCESS){
            storage.queued=1;storage.ufs_flags|=2U;thread_deallocate(worker);
            printf("YukinoXNU: block FIFO depth=%u merge=%u KiB, ordered full-flush fences\n",
                LK_BLOCK_QUEUE_DEPTH,storage.merge_memory ? LK_BLOCK_QUEUE_BYTES/1024:0);
        }else printf("YukinoXNU: block worker unavailable; synchronous fallback\n");
    }
    if(!storage.queued)printf("YukinoXNU: block synchronous I/O (experimental queue disabled)\n");
    int queue_test=0;
    if(virtio && PE_parse_boot_argn("yukino-storage-selftest",&queue_test,sizeof(queue_test)) && queue_test==1)
        queue_selftest();
    storage.bmajor=bdevsw_add(-1,&bops);
    if (storage.bmajor<0) return ENXIO;
    storage.cmajor=cdevsw_add_with_bdev(-1,&cops,storage.bmajor);
    if (storage.cmajor<0) return ENXIO;
    storage.device=makedev(storage.bmajor,0);
    if (!devfs_make_node(storage.device,DEVFS_BLOCK,UID_ROOT,GID_OPERATOR,0640,"yukino0") ||
        !devfs_make_node(makedev(storage.cmajor,0),DEVFS_CHAR,UID_ROOT,GID_OPERATOR,0640,"ryukino0")) return ENXIO;
    storage.error=0;
    printf("YukinoXNU: block root %s %llu MiB %s\n",virtio ? "virtio":"UFS",storage.disk.count*storage.disk.size>>20,
           storage.disk.write ? "read-write":"read-only");
    return 0;
}
int yukino_storage_rootdev(dev_t *device)
{
    if (!device) return EINVAL;
    int error=initialize();
    storage.error=error;
    if (!error) *device=storage.device;
    return error;
}
void yukino_storage_probe(void)
{
    int probe=0;
    if (!PE_parse_boot_argn("yukino-storage-probe",&probe,sizeof(probe)) || probe!=1) return;
    int error=initialize(); storage.error=error;
    printf("YukinoXNU: storage probe status=%d\n",error);
}
void yukino_storage_debug_status(uint32_t *rx_gear, uint32_t *tx_gear, uint32_t *lanes,
    uint32_t *pwr_mode, uint32_t *flags, uint64_t *direct_bytes, uint64_t *bounce_bytes);
void yukino_storage_debug_status(uint32_t *rx_gear, uint32_t *tx_gear, uint32_t *lanes,
    uint32_t *pwr_mode, uint32_t *flags, uint64_t *direct_bytes, uint64_t *bounce_bytes)
{
    if(rx_gear)*rx_gear=storage.ufs_rx_gear;
    if(tx_gear)*tx_gear=storage.ufs_tx_gear;
    if(lanes)*lanes=storage.ufs_rx_lanes ? storage.ufs_rx_lanes : storage.ufs_tx_lanes;
    if(pwr_mode)*pwr_mode=storage.ufs_pwr_mode;
    if(flags)*flags=storage.ufs_flags;
    if(direct_bytes)*direct_bytes=__atomic_load_n(&storage.ufs.direct_bytes,__ATOMIC_RELAXED);
    if(bounce_bytes)*bounce_bytes=__atomic_load_n(&storage.ufs.bounce_bytes,__ATOMIC_RELAXED);
}
#if defined(__clang__)
#pragma clang attribute pop
#endif
