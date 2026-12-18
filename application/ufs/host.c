/* Inherited UFSHCI single-doorbell queue. No reset/PHY/power assumptions. */
#include <lk/ufs.h>
#include <lk/ufshci.h>
#include <lk/endian.h>
#include <lk/memory.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

#define UCD 0x1000U
#define RESPONSE (UCD+512U)
#define PRDT (UCD+1024U)
#define DATA 0x4000U
#define MAX_IO 0x100000U
#define TMR 0x800U
_Static_assert(sizeof(struct utp_transfer_req_desc)==32,"UTRD wire ABI");
_Static_assert(sizeof(struct ufshcd_sg_entry)==16,"PRDT wire ABI");
_Static_assert(sizeof(struct utp_task_req_desc)==80,"UTMRD wire ABI");
_Static_assert(__builtin_offsetof(struct utp_transfer_req_desc,response_upiu_length)==24,"response offset");
_Static_assert(__builtin_offsetof(struct utp_transfer_req_desc,prd_table_length)==28,"PRDT offset");
#define FATAL_IS 0x70884U
static lk_u32 rd(struct lk_ufs_host *h,lk_u32 r){return h->io.read32(h->io.context,r);}
static void wr(struct lk_ufs_host *h,lk_u32 r,lk_u32 v){h->io.write32(h->io.context,r,v);}
static void le32(unsigned char *p,lk_u32 v){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(v>>(i*8));}
static void sync(struct lk_ufs_host *h,lk_u32 off,lk_u32 n,int cpu){h->io.sync(h->io.context,off,n,cpu);}
/* Build a real scatter/gather list, coalescing contiguous pages up to the
 * UFSHCI 256 KiB segment limit. Never DMA into shared edge cache lines. */
static lk_u32 direct_prdt(struct lk_ufs_host *h,void *buffer,lk_u32 bytes)
{
    lk_u32 page=h->direct.page_size,line=h->direct.cache_line,n=0,last=0;
    lk_uptr va=(lk_uptr)buffer;
    if(!h->direct.physical || !h->direct.sync || page<4096 || page>65536 || (page&(page-1)) ||
       !line || line>page || (line&(line-1)) || (va&(line-1)) || (bytes&(line-1)) ||
       va>~(lk_uptr)0-bytes)return 0;
    lk_u64 previous=0;
    while(bytes){
        lk_u32 length=page-(va&(page-1));if(length>bytes)length=bytes;
        lk_u64 address=h->direct.physical(h->direct.context,(const void *)va);
        if(!address || (address&3) || address>~(lk_u64)0-length ||
           (!(h->snapshot.cap&MASK_64_ADDRESSING_SUPPORT) && address+length-1>0xffffffffULL))return 0;
        if(n && address==previous+last && last+length<=0x40000U){
            last+=length;le32(h->io.memory+PRDT+(n-1)*16+12,last-1);
        }else{
            if(n>=(DATA-PRDT)/16)return 0;
            unsigned char *entry=h->io.memory+PRDT+n++*16;
            le32(entry,(lk_u32)address);le32(entry+4,(lk_u32)(address>>32));le32(entry+8,0);le32(entry+12,length-1);
            previous=address;last=length;
        }
        va+=length;bytes-=length;
    }
    return n;
}
static int failed_transfer(struct lk_ufs_host *h,int error,void *buffer,lk_u32 bytes,int writing)
{
    h->ready=0;
    if(h->direct_active){
        /* Slot0 was exclusively ours before submission. UTRLCLR is active
         * low; preserve every other slot. Completion/abort must be observed
         * before the BSD buffer may be returned or unmapped. */
        wr(h,REG_UTP_TRANSFER_REQ_LIST_CLEAR,~1U);
        lk_u64 start=h->io.time_us(h->io.context);unsigned polls=0;
        while(rd(h,REG_UTP_TRANSFER_REQ_DOOR_BELL)&1){
            if((++polls&31)==0 && h->io.time_us(h->io.context)-start>=100000)break;
        }
        if(!(rd(h,REG_UTP_TRANSFER_REQ_DOOR_BELL)&1)){
            if(!writing)h->direct.sync(h->direct.context,buffer,bytes,1);
            h->direct_active=0;
        }
    }
    return error;
}
int lk_ufs_snapshot(const struct lk_dma_io *io,struct lk_ufs_snapshot *s)
{
    if(!s)return LK_BLOCK_INVALID;
    memset(s,0,sizeof(*s));
    if(!io || !io->read32)return LK_BLOCK_INVALID;
    *s=(struct lk_ufs_snapshot){io->read32(io->context,0),io->read32(io->context,8),
        io->read32(io->context,0x34),io->read32(io->context,0x30),
        io->read32(io->context,0x58),io->read32(io->context,0x78),
        io->read32(io->context,0x60),io->read32(io->context,0x20),
        io->read32(io->context,0x18),io->read32(io->context,0x50),io->read32(io->context,0x54),
        {io->read32(io->context,0x38),io->read32(io->context,0x3c),io->read32(io->context,0x40),
         io->read32(io->context,0x44),io->read32(io->context,0x48)}};
    return 0;
}
int lk_ufs_open_inherited(struct lk_ufs_host *h,const struct lk_dma_io *io)
{
    if(!h)return LK_BLOCK_INVALID;
    memset(h,0,sizeof(*h));h->stage=1;
    if(!io || !io->memory || !io->read32 || !io->write32 || !io->sync || !io->time_us ||
       io->bytes<LK_UFS_DMA_BYTES || (io->physical & 4095) ||
       io->physical>~(lk_u64)0-io->bytes)return LK_BLOCK_INVALID;
    h->io=*io;h->timeout_us=5000000;
    lk_ufs_snapshot(io,&h->snapshot);h->stage=2;
    if(h->snapshot.cap==0xffffffffU || h->snapshot.enable==0xffffffffU ||
       !(h->snapshot.enable&1) || (h->snapshot.status&3)!=3 || (h->snapshot.status&0x30))
        return LK_BLOCK_UNSUPPORTED;
    if(h->snapshot.doorbell || h->snapshot.task_doorbell)return LK_BLOCK_BUSY;
    if(!(h->snapshot.cap & (1U<<24)) && io->physical+io->bytes-1>0xffffffffULL)
        return LK_BLOCK_UNSUPPORTED;
    if(h->snapshot.interrupts&FATAL_IS)return LK_BLOCK_IO;
    h->stage=3;
    wr(h,0x24,0); /* IRQ-free, single owner after both queues were checked idle. */
    wr(h,0x60,0);wr(h,0x80,0);
    lk_u64 start=io->time_us(io->context);
    while((rd(h,0x60)|rd(h,0x80))&1)if(io->time_us(io->context)-start>=h->timeout_us)return LK_BLOCK_TIMEOUT;
    if(rd(h,0x58) || rd(h,0x78))return LK_BLOCK_BUSY;
    memset(io->memory,0,LK_UFS_DMA_BYTES);
    sync(h,0,LK_UFS_DMA_BYTES,0);
    wr(h,0x50,(lk_u32)io->physical);wr(h,0x54,io->physical>>32);
    wr(h,REG_UTP_TASK_REQ_LIST_BASE_L,(lk_u32)(io->physical+TMR));
    wr(h,REG_UTP_TASK_REQ_LIST_BASE_H,(io->physical+TMR)>>32);
    wr(h,REG_UTP_TRANSFER_REQ_INT_AGG_CONTROL,0);
    wr(h,REG_UTP_TASK_REQ_LIST_RUN_STOP,1);
    wr(h,0x60,1);h->stage=4;
    if(rd(h,0x50)!=(lk_u32)io->physical || rd(h,0x54)!=io->physical>>32 || !(rd(h,0x60)&1))
        return LK_BLOCK_IO;
    h->ready=1;return 0;
}
static int allowed(const unsigned char *c,unsigned n,lk_u32 size)
{
    if(!c || !n)return 0;
    switch(c[0]){
    case 0x00: return n==6 && !size;
    case 0x03: case 0x12: return n==6 && size==c[4] && c[1]==0;
    case 0x25: return n==10 && size==8;
    case 0x9e: return n==16 && c[1]==0x10 && size==32;
    case 0x28: return n==10 && size && c[1]==0;
    case 0x88: return n==16 && size && c[1]==0;
    default: return 0;
    }
}
static int allowed_write(const unsigned char *c,unsigned n,lk_u32 size)
{
    if(!c || !n)return 0;
    if(c[0]==0x2a)return n==10 && size && !c[1];
    if(c[0]==0x8a)return n==16 && size && !c[1];
    if((c[0]==0x35 && n==10) || (c[0]==0x91 && n==16)){
        if(size)return 0;
        for(unsigned i=1;i<n;++i)if(c[i])return 0;
        return 1; /* IMMED is deliberately forbidden: wait for persistence. */
    }
    return 0;
}
/* Native adaptation of Linux scsi_normalize_sense(), MiCode corot-t-oss
 * cb2ab59a621b, drivers/scsi/scsi_common.c (GPL-2.0).
 * Do not infer NO SENSE from an absent or truncated CHECK CONDITION payload. */
void lk_ufs_decode_sense(struct lk_ufs_host *h,const unsigned char *data,unsigned length)
{
    if(!h)return;
    h->sense_key=h->asc=h->ascq=h->sense_valid=h->sense_format=h->sense_length=h->sense_from_request=0;
    memset(h->sense,0,sizeof(h->sense));
    if(!data || !length)return;
    if(length>sizeof(h->sense))length=sizeof(h->sense);
    memcpy(h->sense,data,length);h->sense_length=(unsigned char)length;
    h->sense_format=data[0]&0x7f;
    if(h->sense_format==0x72 || h->sense_format==0x73){
        if(length<4)return;
        h->sense_key=data[1]&15;h->asc=data[2];h->ascq=data[3];
    }else if(h->sense_format==0x70 || h->sense_format==0x71){
        if(length<3)return;
        h->sense_key=data[2]&15;
        if(length>7 && length>8U+data[7])length=8U+data[7];
        if(length>12)h->asc=data[12];
        if(length>13)h->ascq=data[13];
    }else return;
    h->sense_valid=1;
}
static int transfer(struct lk_ufs_host *h,unsigned char lun,const unsigned char *cdb,unsigned cdb_len,
                     void *out,lk_u32 count,int management,const unsigned char *query,int data_out)
{
    int query_command=management>=2 && management<=4;
    if(!h || !h->ready || (lun>7 && !(management==5 && lun==0xd0)) || count>MAX_IO || (count && !out))return LK_BLOCK_INVALID;
    if(!management && !(data_out ? allowed_write(cdb,cdb_len,count):allowed(cdb,cdb_len,count)))return LK_BLOCK_READ_ONLY;
    h->ocs=15;h->scsi_status=0;h->response=h->query_status=0;
    h->response_code=0;h->response_word1=h->response_word2=h->transferred=0;
    h->opcode=cdb_len ? cdb[0]:0;h->lun=lun;
    lk_ufs_decode_sense(h,0,0);
    unsigned char *mem=h->io.memory,*req=mem+UCD,*rsp=mem+RESPONSE;
    if(rd(h,0x58) || rd(h,0x78)){h->ready=0;return LK_BLOCK_BUSY;}
    memset(mem,0,32);memset(req,0,1024);
    req[0]=management==1 ? 0:query_command ? 0x16:1;req[1]=count ? (data_out ? 0x20:0x40):0;req[2]=lun;req[3]=0; /* task tag equals the owned transfer slot (slot 0). */
    for(unsigned i=0;i<4;++i)req[12+i]=(unsigned char)(count>>(24-i*8));
    if(cdb_len)memcpy(req+16,cdb,cdb_len);
    if(query_command){
        /* Management is limited to fDeviceInit and descriptor reads. */
        req[5]=management==2 ? 0x81:1;
        req[12]=management==2 ? 6:5;req[13]=1;
        if(query){memcpy(req+12,query,8);req[5]=1;}
    }
    le32(mem,(UTP_CMD_TYPE_UFS_STORAGE<<28)|UTP_REQ_DESC_INT_CMD|(count ? (data_out ? UTP_HOST_TO_DEVICE:UTP_DEVICE_TO_HOST):0));le32(mem+8,0xf);
    le32(mem+16,(lk_u32)(h->io.physical+UCD));le32(mem+20,(h->io.physical+UCD)>>32);
    le32(mem+24,(512U/4U)<<16 | (512U/4U));
    int direct=0;
    lk_u32 entries=0;
    if(count && !management && (cdb[0]==0x28 || cdb[0]==0x88 || cdb[0]==0x2a || cdb[0]==0x8a)){
        entries=direct_prdt(h,out,count);direct=entries!=0;
    }
    if(!direct)entries=(count+0x3ffffU)/0x40000U;
    le32(mem+28,(1024U/4U)<<16 | entries);
    for(lk_u32 i=0;!direct && i<entries;++i){
        lk_u64 address=h->io.physical+DATA+i*0x40000U;
        unsigned char *entry=mem+PRDT+i*16;
        lk_u32 len=count-i*0x40000U;if(len>0x40000U)len=0x40000U;
        le32(entry,(lk_u32)address);le32(entry+4,address>>32);le32(entry+8,0);le32(entry+12,len-1);
    }
    if(data_out && count && !direct)memcpy(mem+DATA,out,count);
    sync(h,0,32,0);
    sync(h,UCD,1024+entries*16,0);
    if(direct)h->direct.sync(h->direct.context,out,count,0);
    else if(count)sync(h,DATA,count,0);
    h->direct_active=direct;
    h->stage=5;wr(h,0x58,1);
    lk_u64 start=h->io.time_us(h->io.context);
    unsigned polls=0;
    while(rd(h,0x58)&1){
        /* Completion remains checked on every iteration. Slow timer/status
         * reads are only needed periodically; completion also checks FATAL_IS. */
        if((++polls&31U)==0){
            if(h->io.time_us(h->io.context)-start>=h->timeout_us)return failed_transfer(h,LK_BLOCK_TIMEOUT,out,count,data_out);
            if(rd(h,0x20)&FATAL_IS)return failed_transfer(h,LK_BLOCK_IO,out,count,data_out);
        }
#if defined(__aarch64__)
        __asm__ volatile("yield");
#endif
    }
    sync(h,0,32,1);sync(h,RESPONSE,512,1);
    if(count && !data_out){
        if(direct)h->direct.sync(h->direct.context,out,count,1);
        else sync(h,DATA,count,1);
    }
    h->direct_active=0;
    h->stage=6;
    h->ocs=lk_read_le32(mem+8)&0xff;h->scsi_status=rsp[7];h->response=lk_read_le32(rsp);
    h->response_code=rsp[6];h->response_word1=lk_read_be32(rsp+4);
    h->response_word2=lk_read_be32(rsp+8);
    lk_u32 interrupts=rd(h,0x20);
    if(interrupts&1)wr(h,0x20,1);
    if(h->ocs || (interrupts&FATAL_IS) || rsp[0]!=(management==1 ? 0x20:query_command ? 0x36:0x21) || rsp[2]!=lun || rsp[3]!=req[3]){
        h->ready=0;return LK_BLOCK_IO;
    }
    if(query_command){
        h->query_status=rsp[6];
        if(h->query_status)return LK_BLOCK_UNSUPPORTED;
        if(rsp[12]!=req[12] || rsp[13]!=req[13] || rsp[14]!=req[14] || rsp[15]!=req[15]){
            h->ready=0;return LK_BLOCK_IO;
        }
        h->response=lk_read_be32(rsp+20);
        h->stage=7;return 0;
    }
    if(h->scsi_status){
        unsigned segment=(unsigned)rsp[10]<<8|rsp[11];
        unsigned length=(unsigned)rsp[32]<<8|rsp[33];
        /* CHECK CONDITION is a completed SCSI command, not a failed HCI.
         * Linux ufshcd uses the low SCSI-status byte even if response!=0. */
        if(segment>=2 && segment<=512-32 && length<=segment-2)
            lk_ufs_decode_sense(h,rsp+34,length);
        return LK_BLOCK_IO;
    }
    if(h->response_code)return LK_BLOCK_IO; /* never accept failed response as data */
    lk_u32 residual=lk_read_be32(rsp+12),received=count;
    if((rsp[1]&0x40) || residual>count || (!(rsp[1]&0x20) && residual))return LK_BLOCK_IO;
    if(rsp[1]&0x20){
        /* INQUIRY / REQUEST SENSE use allocation lengths. Short metadata
         * is valid; READ and capacity commands must still return all data. */
        if(!cdb_len || (cdb[0]!=3 && cdb[0]!=0x12))return LK_BLOCK_IO;
        received-=residual;
    }
    if(received && !data_out && !direct)memcpy(out,mem+DATA,received);
    if(direct)h->direct_bytes+=received;else h->bounce_bytes+=received;
    h->transferred=received;
    h->stage=7;return 0;
}

int lk_ufs_scsi_read(struct lk_ufs_host *h,unsigned char lun,const unsigned char *cdb,unsigned cdb_len,
                     void *out,lk_u32 count)
{
    return transfer(h,lun,cdb,cdb_len,out,count,0,0,0);
}
int lk_ufs_nop(struct lk_ufs_host *h)
{
    return transfer(h,0,0,0,0,0,1,0,0);
}

int lk_ufs_device_init(struct lk_ufs_host *h)
{
    int error=transfer(h,0,0,0,0,0,2,0,0);if(error)return error;
    lk_u64 start=h->io.time_us(h->io.context);
    do {
        error=transfer(h,0,0,0,0,0,3,0,0);
        if(error || !h->response)return error;
        lk_u64 pause=h->io.time_us(h->io.context);
        while(h->io.time_us(h->io.context)-pause<500){}
    }while(h->io.time_us(h->io.context)-start<5000000U);
    return LK_BLOCK_TIMEOUT;
}

/* READ_DESCRIPTOR only. The kernel never exposes an arbitrary WRITE query. */
int lk_ufs_read_descriptor(struct lk_ufs_host *h,unsigned id,unsigned index,
                            unsigned char *out,lk_u32 *size)
{
    if(!h || !out || !size || *size<2 || *size>255 || index>255 ||
       (id!=0 && id!=2 && id!=4 && id!=7 && id!=8 && id!=9))return LK_BLOCK_INVALID;
    unsigned char query[8]={1,(unsigned char)id,(unsigned char)index,0,0,0,0,(unsigned char)*size};
    int error=transfer(h,0,0,0,0,0,4,query,0);if(error)return error;
    const unsigned char *rsp=h->io.memory+RESPONSE;
    unsigned length=(unsigned)rsp[18]<<8|rsp[19];
    unsigned segment=(unsigned)rsp[10]<<8|rsp[11];
    /* Linux ufshcd validates the returned descriptor header and length. */
    if(length<2 || length>*size || segment!=length || rsp[32]!=length || rsp[33]!=id)
        return LK_BLOCK_IO;
    memcpy(out,rsp+32,length);*size=length;return 0;
}
int lk_ufs_read_device_info(struct lk_ufs_host *h,struct lk_ufs_device_info *info)
{
    if(!info)return LK_BLOCK_INVALID;
    unsigned char data[255];lk_u32 size=sizeof(data);
    int error=lk_ufs_read_descriptor(h,0,0,data,&size);if(error)return error;
    if(size<0x1a || !data[6] || data[6]>8)return LK_BLOCK_UNSUPPORTED;
    *info=(struct lk_ufs_device_info){(lk_u32)data[16]<<8|data[17],
        (lk_u32)data[24]<<8|data[25],data[6],0};
    for(unsigned lun=0;lun<8;++lun){
        size=sizeof(data);error=lk_ufs_read_descriptor(h,2,lun,data,&size);
        if(error==LK_BLOCK_UNSUPPORTED && h->ready && (h->query_status==0xfc || h->query_status==0xfd))continue;
        if(error)return error;
        if(size<0x13 || data[2]!=lun)return LK_BLOCK_IO;
        if(data[3])info->enabled_luns|=1U<<lun;
    }
    return info->enabled_luns ? 0:LK_BLOCK_NOT_FOUND;
}

int lk_ufs_device_activate(struct lk_ufs_host *h)
{
    if(!h || !h->ready)return LK_BLOCK_INVALID;
    const unsigned char active[6]={0x1b,0,0,0,0x10,0};
    for(unsigned attempt=0;attempt<8;++attempt){
        int error=transfer(h,0xd0,active,6,0,0,5,0,0);
        if(!error || !h->ready || !h->sense_valid || h->sense_key!=6)return error;
    }
    return LK_BLOCK_TIMEOUT;
}

int lk_ufs_scsi_write(struct lk_ufs_host *h,unsigned char lun,const unsigned char *cdb,
                       unsigned n,const void *input,lk_u32 count)
{return transfer(h,lun,cdb,n,(void *)input,count,0,0,1);}
#if defined(__clang__)
#pragma clang attribute pop
#endif
