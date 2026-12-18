/* Emulate the wire protocol and inherited ownership, never touch MMIO hardware. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <lk/ufs.h>
#include <lk/endian.h>
#include <lk/xnu_storage.h>
#include <lk/smccc.h>
#include <platform/ufs.h>

struct model {
    unsigned char *dma,*device_dma,*media,*stable,*direct,*direct_ram;
    unsigned direct_syncs, direct_acquires, direct_entries;int abort_hang,fragmented;
    lk_u64 physical,ticks;
    lk_u32 regs[0x2300/4],ao[0x1000/4],pdn[0x1000/4];
    lk_u32 savepower,debugclock;
    unsigned uics,queries,nops,flag_reads,startups,resets,reset_low;
    unsigned startup_failures;int duplicate_startup,bad_descriptor,unsupported_descriptor,startup_error_up;
    int uic_hang,uic_result,uic_fatal,uic_no_async,uic_line_reset,refclk_hang,firmware_fail,reset_hang,device_stuck;
    unsigned writes,commands,unit_attention,waiting,busy;
    int target_response,descriptor_sense,no_autosense,malformed_sense,cap16_illegal,read16_illegal,permanent_busy,needs_start;
    unsigned power_commands,media_writes,flushes;
    int media_enabled,flush_failure,write16_illegal;
    unsigned char pending_sense[18];
    int hang,bad_tag,short_read,ocs,missing_sync,missing_acquire,unpublished,task_stop_hang;
    lk_u32 pa[2][256];unsigned power_changes;int power_hang,power_bad_status;
};
static struct model *firmware_model;
int lk_smccc_smc64(lk_u32 fid,lk_u64 command,lk_u64 a,lk_u64 b,struct lk_smc_result *out)
{
    assert(fid==0xc2000276 && firmware_model && out);
    assert((command==32 && a<=1 && b==1) || (command==8 && a<=1 && b<=1) ||
           (command==2 && a<=1 && !b));
    if(command==2){
        if(!a){assert(!firmware_model->reset_low);firmware_model->reset_low=1;}
        else {assert(firmware_model->reset_low);firmware_model->reset_low=0;}
    }
    memset(out,0,sizeof(*out));out->a[0]=firmware_model->firmware_fail ? ~(lk_u64)0:0;
    return 0;
}
static void le32(unsigned char *p,lk_u32 n){for(unsigned i=0;i<4;++i)p[i]=n>>(i*8);}
static void be32(unsigned char *p,lk_u32 n){for(unsigned i=0;i<4;++i)p[i]=n>>(24-i*8);}
static unsigned char *pointer(struct model *m,lk_u64 address,unsigned bytes)
{
    if(address>=0x800000000ULL && m->direct_ram){
        lk_u64 offset=address-0x800000000ULL;
        if(m->fragmented){assert(offset%8192<4096 && bytes<=4096-offset%8192);offset=(offset/8192)*4096+offset%8192;}
        assert(offset<=0x100000 && bytes<=0x100000-offset);
        return m->direct_ram+offset;
    }
    assert(address>=m->physical && address-m->physical<=LK_UFS_DMA_BYTES &&
           bytes<=LK_UFS_DMA_BYTES-(address-m->physical));
    return m->device_dma+(address-m->physical);
}
static lk_u32 rd(void *context,lk_u32 reg)
{
    struct model *m=context; assert(!(reg&3) && reg<sizeof(m->regs));return m->regs[reg/4];
}
static void scsi_condition(struct model *m,unsigned char *rsp,unsigned key,unsigned asc,unsigned ascq)
{
    rsp[7]=2;rsp[6]=m->target_response ? 1:0;
    memset(m->pending_sense,0,18);
    if(m->descriptor_sense){
        m->pending_sense[0]=0x72;m->pending_sense[1]=key;
        m->pending_sense[2]=asc;m->pending_sense[3]=ascq;
    }else{
        m->pending_sense[0]=0x70;m->pending_sense[2]=key;
        m->pending_sense[7]=10;m->pending_sense[12]=asc;m->pending_sense[13]=ascq;
    }
    if(!m->no_autosense){
        rsp[11]=20;rsp[33]=m->malformed_sense ? 255:18;
        memcpy(rsp+34,m->pending_sense,18);
    }
}
static void wr(void *context,lk_u32 reg,lk_u32 n)
{
    struct model *m=context;assert(!(reg&3) && reg<sizeof(m->regs));++m->writes;
    if(reg==0x20){m->regs[reg/4]&=~n;return;}
    if(reg==0x5c){assert(n==~1U);if(!m->abort_hang)m->regs[0x58/4]&=~1U;return;}
    m->regs[reg/4]=n;
    if(reg==0x80 && !n && m->task_stop_hang){m->regs[reg/4]=1;return;}
    if(reg==0x144){if(!m->refclk_hang)m->regs[reg/4]=n|2;return;}
    if(reg==0x34 && !n){
        ++m->resets;
        if(m->reset_hang){m->regs[reg/4]=1;return;}
        m->regs[0x58/4]=0;m->regs[0x78/4]=0;m->regs[0x30/4]=8;
        m->regs[0x22c8/4]=1;return;
    }
    if(reg==0x90){
        ++m->uics;if(m->uic_hang)return;
        m->regs[0x98/4]=m->uic_result;
        if(m->uic_fatal){m->regs[0x20/4]|=4;return;}
        unsigned attr=m->regs[0x94/4]>>16;
        if(n==1 || n==3)m->regs[0x9c/4]=attr>=0x1500 && attr<0x1600 ? m->pa[n==3][attr-0x1500]:
            attr==0xd0a6 ? m->savepower:attr==0xd0a1 ? m->debugclock:0;
        if(n==2 || n==4){if(attr==0xd0a6)m->savepower=m->regs[0x9c/4];
            if(attr==0xd0a1)m->debugclock=m->regs[0x9c/4];
            if(attr>=0x1500 && attr<0x1600)m->pa[n==4][attr-0x1500]=m->regs[0x9c/4];
            if(n==2 && attr==0x1571){++m->power_changes;
                if(!m->power_hang)m->regs[0x20/4]|=0x10;
                if(m->power_bad_status)m->regs[0x30/4]=0x20f;
            }
        }
        if(n==0x16){
            ++m->startups;
            if(m->startup_error_up){
                m->regs[0x98/4]=1;m->regs[0x22c8/4]=0x20000001;
                m->regs[0x30/4]=0x10f;m->regs[0x20/4]|=0x400;return;
            }
            if(m->startup_failures || (m->duplicate_startup && (m->regs[0x30/4]&1))){
                if(m->startup_failures)--m->startup_failures;
                m->regs[0x98/4]=1;m->regs[0x20/4]|=0x400;return;
            }
        }
        if(n==0x18 || n==0x16){m->regs[0x22c8/4]=0x20000001;m->regs[0x30/4]=0x10f;}
        m->regs[0x20/4]|=0x400|(n==0x18 && !m->uic_no_async ? 0x20:0);
        if(m->uic_line_reset){m->regs[0x20/4]|=4;m->regs[0x38/4]=0x80000010;}
        return;
    }
    if(reg!=0x58)return;
    assert(n==1 && m->regs[0x60/4]==1 && !m->regs[0x24/4]);++m->commands;
    if(m->hang)return;
    lk_u64 list=(lk_u64)m->regs[0x54/4]<<32|m->regs[0x50/4];
    unsigned char *tr=pointer(m,list,32);
    if (!(lk_read_le32(tr)&(1U<<28))) {
        /* CPU cache contains a request, but RAM/device still sees zeros. */
        ++m->unpublished;m->regs[0x58/4]=0;m->regs[0x20/4]|=1;return;
    }
    assert(lk_read_le32(tr+8)==15);
    unsigned char *cmd=pointer(m,lk_read_le64(tr+16),512);
    lk_u32 expected=cmd[0]==1 ? lk_read_be32(cmd+12):0,dw=lk_read_le32(tr);
    int writing=cmd[16]==0x8a || cmd[16]==0x2a;
    assert(dw==((1U<<28)|(1U<<24)|(expected ? (writing ? 1U:2U)<<25:0)));
    assert((cmd[0]==0 || cmd[0]==1 || cmd[0]==0x16) && cmd[1]==(expected ? (writing ? 0x20:0x40):0) && cmd[3]==0);
    unsigned char *rsp=cmd+((lk_read_le32(tr+24)>>16)*4);
    assert((lk_read_le32(tr+24)&0xffff)*4==512);
    rsp[0]=0x21;rsp[2]=cmd[2];rsp[3]=m->bad_tag ? 1:cmd[3];
    le32(tr+8,m->ocs);
    if(cmd[0]==0){++m->nops;rsp[0]=0x20;}
    else if(cmd[0]==0x16){
        ++m->queries;rsp[0]=0x36;memcpy(rsp+12,cmd+12,4);
        if(cmd[12]==1){
            assert(cmd[5]==1 && !cmd[15] && !cmd[18] && cmd[19]==255);
            unsigned char *d=rsp+32;unsigned n=cmd[13]==0 ? 0x59:0x2d;
            d[0]=n;d[1]=cmd[13];
            if(cmd[13]==0){assert(!cmd[14]);d[6]=1;d[16]=4;d[24]=1;d[25]=0xce;}
            else {assert(cmd[13]==2);d[2]=cmd[14];d[3]=cmd[14]==2;}
            rsp[19]=n;rsp[11]=n;
            if(m->bad_descriptor)d[0]=n+1;
            if(m->unsupported_descriptor)rsp[6]=0xfc;
        }else if(cmd[12]==6){assert(cmd[5]==0x81);m->flag_reads=2;}
        else {assert(cmd[12]==5 && cmd[5]==1);
            be32(rsp+20,m->device_stuck || m->flag_reads ? 1:0);
            if(m->flag_reads)--m->flag_reads;}
    }else if(cmd[2]==0xd0){
        assert(cmd[16]==0x1b && cmd[20]==0x10 && !expected);
        ++m->power_commands;m->needs_start=0;
    }else if(cmd[2]!=2){scsi_condition(m,rsp,5,0x25,0);
    }else if(cmd[16]!=3 && m->unit_attention){
        --m->unit_attention;scsi_condition(m,rsp,6,0x29,0);
    }else if(cmd[16]!=3 && (m->busy || m->permanent_busy)){
        if(m->busy)--m->busy;
        rsp[7]=8;
    }else if(cmd[16]!=3 && m->needs_start){
        scsi_condition(m,rsp,2,4,2);
    }else if(cmd[16]!=3 && m->waiting){
        --m->waiting;scsi_condition(m,rsp,2,4,1);
    }else if((cmd[16]==0x9e && m->cap16_illegal) || (cmd[16]==0x88 && m->read16_illegal) || (cmd[16]==0x8a && m->write16_illegal)){
        scsi_condition(m,rsp,5,0x20,0);
    }else if(expected){
        unsigned entries=lk_read_le32(tr+28)&0xffff;
        unsigned char *prdt=cmd+(lk_read_le32(tr+28)>>16)*4;
        assert(entries && entries<=256);
        if(m->direct)m->direct_entries=entries;
        unsigned total=0;
        for(unsigned i=0;i<entries;++i){
            unsigned char *e=prdt+i*16;unsigned count=lk_read_le32(e+12)+1;
            assert(count && count<=0x40000);
            unsigned char *data=pointer(m,lk_read_le64(e),count);
            assert(cmd[16]==0x9e || cmd[16]==0x88 || cmd[16]==0x25 || cmd[16]==0x28 || cmd[16]==3 || writing);
            if(cmd[16]==3){assert(expected==18);memcpy(data,m->pending_sense,18);
                if(m->descriptor_sense){rsp[1]|=0x20;be32(rsp+12,10);}
            }else if(cmd[16]==0x25){assert(expected==8);be32(data,0x1fffff);be32(data+4,4096);
            }else if(cmd[16]==0x9e){
                assert(cmd[17]==0x10 && expected==32 && cmd[29]==32);
                /* >4 GiB LUN, physical sector 4096. */
                memset(data,0,count);be32(data+4,0x1fffff);be32(data+8,4096);
            }else{
                lk_u64 lba=(cmd[16]==0x28 || cmd[16]==0x2a) ? lk_read_be32(cmd+18):(lk_u64)lk_read_be32(cmd+18)<<32|lk_read_be32(cmd+22);
                assert(expected==((cmd[16]==0x28 || cmd[16]==0x2a) ? ((unsigned)cmd[23]<<8|cmd[24]):lk_read_be32(cmd+26))*4096);
                if(m->media_enabled){
                    assert(lba*4096+total+count<=4*1024*1024);
                    if(writing){memcpy(m->media+lba*4096+total,data,count);++m->media_writes;}
                    else memcpy(data,m->media+lba*4096+total,count);
                }else{
                    assert(!writing);
                    for(unsigned j=0;j<count;++j)data[j]=(unsigned char)(lba+total+j);
                }
            }
            total+=count;
        }
        assert(total==expected);
    }else if(cmd[16]==0x35){
        assert(m->media_enabled);++m->flushes;
        if(m->flush_failure)scsi_condition(m,rsp,4,0x44,0);
        else memcpy(m->stable,m->media,4*1024*1024);
    }else assert(cmd[16]==0);
    if(m->short_read)rsp[1]|=0x20;
    m->regs[0x58/4]=0;m->regs[0x20/4]|=1;
}
static lk_u64 tick(void *context){struct model *m=context;return m->ticks+=1000;}
static void sync_dma(void *context,lk_u32 off,lk_u32 n,int cpu)
{
    struct model *m=context;
    assert(off<=LK_UFS_DMA_BYTES && n<=LK_UFS_DMA_BYTES-off && m->dma);
    if(m->missing_sync || (cpu && m->missing_acquire) || !n)return;
    /* Separate CPU-cache and device/RAM views, at actual cache-line granularity. */
    unsigned first=off&~63U,last=(off+n+63)&~63U;assert(last<=LK_UFS_DMA_BYTES);
    if(cpu)memcpy(m->dma+first,m->device_dma+first,last-first);
    else memcpy(m->device_dma+first,m->dma+first,last-first);
}
static struct lk_dma_io fixture(struct model *m)
{
    unsigned char *dma=m->dma,*device_dma=m->device_dma,*media=m->media,*stable=m->stable;memset(m,0,sizeof(*m));
    m->media=media;m->stable=stable;
    m->dma=dma;m->device_dma=device_dma;memset(device_dma,0,LK_UFS_DMA_BYTES);m->physical=0x140000000ULL;
    m->regs[0]=1U<<24;m->regs[8/4]=0x400;m->regs[0x34/4]=1;m->regs[0x30/4]=0x10f;m->regs[0x60/4]=1;
    m->regs[0x2240/4]=0x360000;m->regs[0x22c8/4]=0x20000001;
    m->savepower=0x4d;firmware_model=m;
    return (struct lk_dma_io){m,rd,wr,tick,sync_dma,dma,m->physical,LK_UFS_DMA_BYTES};
}
static lk_u32 side_read(void *context,lk_u32 offset)
{return ((lk_u32 *)context)[offset/4];}
static void side_write(void *context,lk_u32 offset,lk_u32 value)
{
    lk_u32 *p=context;
    assert(offset==0xc || offset==0x48 || offset==0x4c);
    if(offset==0xc)p[1]&=~value;
    else p[offset/4]=value;
}
static void link_tests(struct model *m)
{
    struct lk_dma_io io=fixture(m),ao={.context=m->ao,.read32=side_read,.write32=side_write},
        pdn={.context=m->pdn,.read32=side_read,.write32=side_write};
    struct lk_ufs_link_state s;struct lk_ufs_host h;struct lk_ufs_uic_result u;
    m->ao[1]=15;m->pdn[1]=3;
    m->regs[0x22c0/4]=0x12345678;
    assert(!mt6985_ufs_prepare(&io,&ao,&pdn,&s,0));
    assert(s.stage==9 && !s.restarted && m->savepower==13 && m->debugclock==0 &&
           s.refclk_after==3 && !m->ao[1] && !m->pdn[1] && m->regs[0x22c0/4]==0x12345678);
    assert(!lk_ufs_open_inherited(&h,&io) && !lk_ufs_nop(&h) && m->nops==1);
    assert(!lk_ufs_device_init(&h) && m->queries==4);
    io=fixture(m);m->regs[0x22c8/4]=0x30000001;
    assert(!mt6985_ufs_prepare(&io,&ao,&pdn,&s,0) && !s.restarted && s.uic.command==2);
    io=fixture(m);m->regs[0x22c8/4]=0x10000001;
    assert(!mt6985_ufs_prepare(&io,&ao,&pdn,&s,0) && s.restarted);
    io=fixture(m);m->regs[0x58/4]=1;
    assert(mt6985_ufs_prepare(&io,&ao,&pdn,&s,0)==LK_BLOCK_BUSY && !m->writes);
    assert(mt6985_ufs_prepare(&io,&ao,&pdn,&s,1)==LK_BLOCK_BUSY && !m->writes);
    m->regs[0x50/4]=(lk_u32)m->physical;m->regs[0x54/4]=m->physical>>32;
    m->regs[0x20/4]=4;m->regs[0x30/4]=0x108;
    assert(!mt6985_ufs_prepare(&io,&ao,&pdn,&s,1) && s.restarted && !m->regs[0x58/4]);
    assert(!lk_ufs_open_inherited(&h,&io) && !lk_ufs_nop(&h) && !lk_ufs_device_init(&h));
    io=fixture(m);m->duplicate_startup=1;
    assert(!mt6985_ufs_prepare(&io,&ao,&pdn,&s,LK_UFS_COLD) && s.startup_count==1 && m->startups==1 && m->resets==1);
    io=fixture(m);m->startup_failures=2;
    assert(!mt6985_ufs_prepare(&io,&ao,&pdn,&s,LK_UFS_COLD) && s.startup_count==3 &&
        s.startup_result[0]==1 && s.startup_result[1]==1 && !s.startup_result[2] && m->resets==3);
    io=fixture(m);m->startup_error_up=1;
    assert(mt6985_ufs_prepare(&io,&ao,&pdn,&s,LK_UFS_COLD)==LK_BLOCK_IO && s.startup_count==3);
    io=fixture(m);m->startup_failures=3;
    assert(mt6985_ufs_prepare(&io,&ao,&pdn,&s,LK_UFS_COLD)==LK_BLOCK_IO && s.startup_count==3);
    io=fixture(m);m->regs[0x58/4]=1;
    assert(mt6985_ufs_prepare(&io,&ao,&pdn,&s,LK_UFS_COLD)==LK_BLOCK_BUSY && !m->writes);
    io=fixture(m);m->reset_hang=1;
    assert(mt6985_ufs_prepare(&io,&ao,&pdn,&s,1)==LK_BLOCK_TIMEOUT && s.stage==4);
    io=fixture(m);m->firmware_fail=1;
    assert(mt6985_ufs_prepare(&io,&ao,&pdn,&s,0)==LK_BLOCK_UNSUPPORTED && !m->writes);
    io=fixture(m);m->refclk_hang=1;
    assert(mt6985_ufs_prepare(&io,&ao,&pdn,&s,0)==LK_BLOCK_TIMEOUT && s.stage==3);
    io=fixture(m);m->uic_hang=1;
    assert(lk_ufs_uic(&io,1,0xd0a60000,0,&u)==LK_BLOCK_TIMEOUT);
    io=fixture(m);m->uic_result=1;
    assert(lk_ufs_uic(&io,2,0xd0a80000,0,&u)==LK_BLOCK_IO && u.result==1);
    io=fixture(m);m->uic_no_async=1;
    assert(lk_ufs_uic(&io,0x18,0,0,&u)==LK_BLOCK_TIMEOUT);
    io=fixture(m);m->uic_line_reset=1;
    assert(!lk_ufs_uic(&io,0x16,0,0,&u) && !(m->regs[0x20/4]&4));
    io=fixture(m);m->uic_line_reset=1;m->regs[0x3c/4]=0x80008002;
    assert(lk_ufs_uic(&io,0x16,0,0,&u)==LK_BLOCK_IO && u.errors[1]==0x80008002);
    io=fixture(m);m->uic_fatal=1;
    assert(lk_ufs_uic(&io,1,0xd0a60000,0,&u)==LK_BLOCK_IO && (m->regs[0x20/4]&4));
    io=fixture(m);m->regs[0x24/4]=0x400;
    assert(lk_ufs_uic(&io,1,0,0,&u)==LK_BLOCK_BUSY && !m->writes);
    io=fixture(m);assert(lk_ufs_uic(&io,0x99,0,0,&u)==LK_BLOCK_UNSUPPORTED && !m->writes);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));m->device_stuck=1;
    assert(lk_ufs_device_init(&h)==LK_BLOCK_TIMEOUT);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));
    struct lk_ufs_device_info info;
    assert(!lk_ufs_read_device_info(&h,&info) && info.spec_version==0x400 &&
        info.manufacturer==0x1ce && info.enabled_luns==4 && m->queries==9);
    m->bad_descriptor=1;
    assert(lk_ufs_read_device_info(&h,&info)==LK_BLOCK_IO);
    m->bad_descriptor=0;m->unsupported_descriptor=1;
    assert(lk_ufs_read_device_info(&h,&info)==LK_BLOCK_UNSUPPORTED && h.ready && h.query_status==0xfc);
    unsigned char descriptor[255];lk_u32 size=255;unsigned before=m->commands;
    assert(lk_ufs_read_descriptor(&h,1,0,descriptor,&size)==LK_BLOCK_INVALID && m->commands==before);
    io=fixture(m);m->regs[0x28/4]=1;
    assert(mt6985_ufs_prepare(&io,&ao,&pdn,&s,1)==LK_BLOCK_UNSUPPORTED && !m->writes);
}
static void scsi_tests(struct model *m)
{
    struct lk_dma_io io=fixture(m);struct lk_ufs_host h;struct lk_ufs_device dev;struct lk_block disk;
    assert(lk_ufs_device_activate(0)==LK_BLOCK_INVALID);
    const unsigned char fixed[]={0xf0,0,6,0,0,0,0,10,0,0,0,0,0x29,0};
    const unsigned char descriptor[]={0x72,2,4,1,0,0,0,0};
    lk_ufs_decode_sense(&h,fixed,sizeof(fixed));
    assert(h.sense_valid && h.sense_format==0x70 && h.sense_key==6 && h.asc==0x29);
    lk_ufs_decode_sense(&h,descriptor,sizeof(descriptor));
    assert(h.sense_valid && h.sense_key==2 && h.asc==4 && h.ascq==1);
    lk_ufs_decode_sense(&h,descriptor,2);assert(!h.sense_valid);
    lk_ufs_decode_sense(&h,0,0);assert(!h.sense_valid && !h.sense_length);
    assert(!lk_ufs_open_inherited(&h,&io));
    m->target_response=1;m->unit_attention=1;
    const unsigned char tur[6]={0};
    assert(lk_ufs_scsi_read(&h,2,tur,6,0,0)==LK_BLOCK_IO && h.ready && h.response_code==1 &&
        h.scsi_status==2 && h.sense_valid && h.sense_key==6 && h.asc==0x29);
    assert(!lk_ufs_device_open(&h,2,&dev,&disk) && !m->resets);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));
    m->descriptor_sense=1;m->unit_attention=3;m->target_response=1;
    assert(!lk_ufs_device_open(&h,2,&dev,&disk) && h.ready && !m->resets && m->commands==5);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));
    m->no_autosense=1;m->unit_attention=1;
    assert(!lk_ufs_device_open(&h,2,&dev,&disk) && m->commands==4 && h.ready);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));
    m->descriptor_sense=1;m->no_autosense=1;m->unit_attention=1;
    assert(!lk_ufs_device_open(&h,2,&dev,&disk) && m->commands==4 && h.ready);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));
    m->malformed_sense=1;m->unit_attention=1;
    assert(lk_ufs_scsi_read(&h,2,tur,6,0,0)==LK_BLOCK_IO && h.ready && !h.sense_valid);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));m->waiting=3;m->busy=2;
    assert(!lk_ufs_device_open(&h,2,&dev,&disk) && m->ticks>=500000 && !m->resets);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));m->needs_start=1;
    assert(!lk_ufs_device_open(&h,2,&dev,&disk) && m->power_commands==1 && !m->resets);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));m->permanent_busy=1;
    assert(lk_ufs_device_open(&h,2,&dev,&disk)==LK_BLOCK_TIMEOUT && h.ready && !m->resets);
    io=fixture(m);assert(!lk_ufs_open_inherited(&h,&io));m->cap16_illegal=1;m->read16_illegal=1;
    assert(!lk_ufs_device_open(&h,2,&dev,&disk) && disk.count==0x200000 && disk.size==4096);
    unsigned char data[4096];assert(!disk.read(disk.context,123,1,data) && data[0]==123);
    unsigned cached=m->commands;
    assert(dev.read10 && !disk.read(disk.context,124,1,data) && data[0]==124 && m->commands==cached+1);
    assert(lk_ufs_device_open(&h,1,&dev,&disk)==LK_BLOCK_IO && h.ready && h.sense_key==5 && h.asc==0x25);
}
static void write_tests(struct model *m)
{
    struct lk_dma_io io=fixture(m);struct lk_ufs_host h;struct lk_ufs_device dev;struct lk_block disk;
    assert(!lk_ufs_open_inherited(&h,&io) && !lk_ufs_device_open(&h,2,&dev,&disk));
    m->media_enabled=1;memset(m->media,0xa5,4*1024*1024);memset(m->stable,0xa5,4*1024*1024);
    assert(!disk.write && !disk.flush);
    assert(lk_ufs_device_enable_writes(&dev,&disk,0,512)==LK_BLOCK_INVALID);
    assert(!lk_ufs_device_enable_writes(&dev,&disk,16,512));
    unsigned char *data=malloc(257*4096),*back=malloc(257*4096);assert(data && back);
    for(unsigned i=0;i<257*4096;++i)data[i]=(unsigned char)(i*37);
    unsigned before=m->commands;
    assert(disk.write(disk.context,15,1,data)==LK_BLOCK_INVALID && m->commands==before);
    assert(disk.write(disk.context,527,2,data)==LK_BLOCK_INVALID && m->commands==before);
    assert(!disk.write(disk.context,17,257,data) && m->commands==before+2);
    assert(!disk.read(disk.context,17,257,back) && !memcmp(data,back,257*4096));
    assert(m->stable[17*4096+1]==0xa5 && !disk.flush(disk.context));
    assert(!memcmp(m->stable+17*4096,data,257*4096));
    assert(m->media[16*4096-1]==0xa5 && m->media[528*4096]==0xa5);
    m->write16_illegal=1;assert(!disk.write(disk.context,16,1,data));m->write16_illegal=0;
    before=m->commands;assert(dev.write10);
    data[0]^=1;assert(!disk.write(disk.context,16,1,data) && m->commands==before+1);m->flush_failure=1;
    assert(disk.flush(disk.context)==LK_BLOCK_IO && h.ready && m->stable[16*4096]==0xa5);
    m->flush_failure=0;assert(!disk.flush(disk.context) && m->stable[16*4096]==data[0]);
    unsigned char forbidden[16]={0x42};before=m->commands;
    assert(lk_ufs_scsi_write(&h,2,forbidden,16,data,4096)==LK_BLOCK_READ_ONLY && before==m->commands);
    m->hang=1;h.timeout_us=2000;before=m->commands;
    assert(disk.write(disk.context,16,1,data)==LK_BLOCK_TIMEOUT && !h.ready && m->commands==before+1);
    assert(disk.write(disk.context,16,1,data) && m->commands==before+1);
    free(data);free(back);
}
static struct lk_dma_io power_fixture(struct model *m)
{
    struct lk_dma_io io=fixture(m);
    m->pa[0][0x71]=0x22;m->pa[0][0x87]=5;m->pa[1][0x87]=4;
    m->pa[0][0x61]=m->pa[0][0x81]=2;
    return io;
}
static void power_tests(struct model *m)
{
    struct lk_ufs_power_state state;struct lk_dma_io io=power_fixture(m);
    assert(!mt6985_ufs_power(&io,&state,3));
    assert(state.before==0x22 && state.mode==0x11 && state.stage==6 && state.changed &&
        state.rx_gear==3 && state.tx_gear==3 && state.rx_lanes==2 && state.tx_lanes==2 &&
        state.hs_series==2 && m->power_changes==2 && m->pa[0][0xd4]==3);
    assert(m->pa[0][0x52]==0x48 && m->pa[1][0x56]==0x48);
    io=power_fixture(m);assert(!mt6985_ufs_power(&io,&state,5));
    assert(state.tx_gear==4 && state.rx_gear==4 && m->pa[0][0xd4]==1);
    io=power_fixture(m);m->pa[1][0x87]=1;
    assert(!mt6985_ufs_power(&io,&state,3) && state.tx_gear==1);
    io=power_fixture(m);m->pa[1][0x87]=0;
    assert(mt6985_ufs_power(&io,&state,3)==LK_BLOCK_UNSUPPORTED && !state.changed && !m->power_changes);
    io=power_fixture(m);m->power_hang=1;
    assert(mt6985_ufs_power(&io,&state,3)==LK_BLOCK_TIMEOUT && state.changed && m->ticks>=500000);
    io=power_fixture(m);m->power_bad_status=1;
    assert(mt6985_ufs_power(&io,&state,3)==LK_BLOCK_IO && state.changed);
    assert(mt6985_ufs_power(&io,&state,0)==LK_BLOCK_INVALID);
    puts("MT6985 HS negotiation: advertised gear/lane limits, FASTAUTO -> FAST, peer sync, asynchronous power completion and failure guards passed");
}
static lk_u64 direct_address(void *context,const void *buffer)
{
    struct model *m=context;lk_uptr p=(lk_uptr)buffer,base=(lk_uptr)m->direct;
    if(p<base || p-base>=0x100000)return 0;
    lk_u64 off=p-base;
    return 0x800000000ULL+(m->fragmented ? (off/4096)*8192+off%4096:off);
}
static void direct_sync(void *context,void *buffer,lk_u32 bytes,int cpu)
{
    struct model *m=context;unsigned offset=(unsigned)((unsigned char *)buffer-m->direct);
    assert(offset<=0x100000 && bytes<=0x100000-offset);
    if(cpu){++m->direct_acquires;memcpy(buffer,m->direct_ram+offset,bytes);}
    else {++m->direct_syncs;memcpy(m->direct_ram+offset,buffer,bytes);}
}
static void direct_tests(struct model *m)
{
    unsigned char *data=aligned_alloc(4096,0x101000),*ram=malloc(0x100000);assert(data && ram);
    for(unsigned fragmented=0;fragmented<2;++fragmented){
        struct lk_dma_io io=fixture(m);struct lk_ufs_host h;struct lk_ufs_device d;struct lk_block disk;
        assert(!lk_ufs_open_inherited(&h,&io) && !lk_ufs_device_open(&h,2,&d,&disk));
        m->direct=data;m->direct_ram=ram;m->fragmented=fragmented;
        h.direct.context=m;h.direct.physical=direct_address;h.direct.sync=direct_sync;
        h.direct.page_size=4096;h.direct.cache_line=64;
        lk_u64 bounce=h.bounce_bytes;
        assert(!disk.read(disk.context,3,256,data));
        assert(h.direct_bytes==0x100000 && h.bounce_bytes==bounce && !h.direct_active);
        assert(m->direct_syncs==1 && m->direct_acquires==1 && m->direct_entries==(fragmented ? 256:4));
        for(unsigned i=0;i<0x100000;++i)assert(data[i]==(unsigned char)(3+i));
        assert(!disk.read(disk.context,3,1,data+1) && h.bounce_bytes==bounce+4096); /* Edge-line fallback. */
        h.snapshot.cap&=~(1U<<24);
        assert(!disk.read(disk.context,3,1,data) && h.bounce_bytes==bounce+8192); /* Unsupported DMA width falls back. */
        h.snapshot.cap|=1U<<24;
        assert(!lk_ufs_device_enable_writes(&d,&disk,2,512));m->media_enabled=1;
        memset(data,0x5a,0x100000);assert(!disk.write(disk.context,4,256,data));
        assert(h.direct_bytes==0x200000 && !memcmp(m->media+4*4096,data,0x100000));
        assert(!disk.flush(disk.context) && !memcmp(m->stable+4*4096,data,0x100000));
        m->hang=1;h.timeout_us=2000;
        assert(disk.write(disk.context,4,1,data)==LK_BLOCK_TIMEOUT && !h.direct_active && !h.ready);
        m->direct=m->direct_ram=NULL;
    }
    struct lk_dma_io io=fixture(m);struct lk_ufs_host h;struct lk_ufs_device d;struct lk_block disk;
    assert(!lk_ufs_open_inherited(&h,&io) && !lk_ufs_device_open(&h,2,&d,&disk));
    m->direct=data;m->direct_ram=ram;
    h.direct.context=m;h.direct.physical=direct_address;h.direct.sync=direct_sync;
    h.direct.page_size=4096;h.direct.cache_line=64;
    m->hang=m->abort_hang=1;h.timeout_us=2000;
    assert(disk.read(disk.context,3,1,data)==LK_BLOCK_TIMEOUT && h.direct_active && !h.ready);
    unsigned before=m->commands;assert(disk.read(disk.context,3,1,data) && m->commands==before);
    /* Model tears down the bus before returning the deliberately pinned buffer. */
    m->regs[0x58/4]=0;m->direct=m->direct_ram=NULL;free(data);free(ram);
    puts("UFS direct DMA: contiguous/fragmented PRDT, cache ownership, edge fallback, writes, flush, timeout cancellation and quarantine passed");
}
int main(void)
{
    struct model m={.dma=aligned_alloc(4096,LK_UFS_DMA_BYTES),
        .device_dma=aligned_alloc(4096,LK_UFS_DMA_BYTES),
        .media=malloc(4*1024*1024),.stable=malloc(4*1024*1024)};assert(m.dma && m.device_dma);
    struct lk_dma_io io=fixture(&m);struct lk_ufs_host host;struct lk_ufs_device device;struct lk_block disk;
    struct lk_ufs_snapshot snapshot;assert(!lk_ufs_snapshot(&io,&snapshot) && !m.writes);
    assert(!lk_ufs_open_inherited(&host,&io));
    assert(((lk_u64)m.regs[0x74/4]<<32|m.regs[0x70/4])==m.physical+0x800 && m.regs[0x80/4]==1);
    m.unit_attention=1;assert(!lk_ufs_device_open(&host,2,&device,&disk));
    assert(disk.size==4096 && disk.count==0x200000 && !disk.write && !disk.flush && m.commands==3);
    unsigned char *data=malloc(0x101000);assert(data);
    assert(!disk.read(disk.context,0x123,257,data));
    for(unsigned i=0;i<0x100000;++i)assert(data[i]==(unsigned char)(0x123+i));
    for(unsigned i=0;i<4096;++i)assert(data[0x100000+i]==(unsigned char)(0x223+i));
    assert(disk.read(disk.context,disk.count,1,data)==LK_BLOCK_INVALID);
    unsigned before=m.commands;unsigned char forbidden[16]={0x8a};
    assert(lk_ufs_scsi_read(&host,2,forbidden,16,data,4096)==LK_BLOCK_READ_ONLY && before==m.commands);
    unsigned char power[6]={0x1b,0,0,0,0x10,0};
    assert(lk_ufs_scsi_read(&host,0,power,6,0,0)==LK_BLOCK_READ_ONLY && before==m.commands);
    /* A nonexistent LUN is a SCSI failure, not a fatal host error. */
    assert(lk_ufs_device_open(&host,1,&device,&disk)==LK_BLOCK_IO && host.ready && host.sense_key==5);
    m.bad_tag=1;unsigned char tur[6]={0};assert(lk_ufs_scsi_read(&host,2,tur,6,NULL,0)==LK_BLOCK_IO && !host.ready);
    io=fixture(&m);m.regs[0x58/4]=1;assert(lk_ufs_open_inherited(&host,&io)==LK_BLOCK_BUSY && !m.writes);
    io=fixture(&m);m.regs[0x78/4]=1;assert(lk_ufs_open_inherited(&host,&io)==LK_BLOCK_BUSY && !m.writes);
    io=fixture(&m);m.task_stop_hang=1;
    assert(lk_ufs_open_inherited(&host,&io)==LK_BLOCK_TIMEOUT && host.stage==3 && !m.regs[0x58/4]);
    io=fixture(&m);m.regs[0]=0;assert(lk_ufs_open_inherited(&host,&io)==LK_BLOCK_UNSUPPORTED && !m.writes);
    io=fixture(&m);m.regs[0x20/4]=0x800;assert(lk_ufs_open_inherited(&host,&io)==LK_BLOCK_IO && !m.writes);
    io=fixture(&m);assert(!lk_ufs_open_inherited(&host,&io));m.hang=1;host.timeout_us=2000;
    assert(lk_ufs_scsi_read(&host,2,tur,6,NULL,0)==LK_BLOCK_TIMEOUT && !host.ready);
    before=m.commands;assert(lk_ufs_scsi_read(&host,2,tur,6,NULL,0) && before==m.commands && m.regs[0x58/4]==1);
    io=fixture(&m);assert(!lk_ufs_open_inherited(&host,&io));m.ocs=1;
    assert(lk_ufs_scsi_read(&host,2,tur,6,NULL,0)==LK_BLOCK_IO && !host.ready);
    io=fixture(&m);assert(!lk_ufs_open_inherited(&host,&io));m.short_read=1;
    memset(data,0xa5,4096);unsigned char read[16]={0x88};read[13]=1;
    assert(lk_ufs_scsi_read(&host,2,read,16,data,4096)==LK_BLOCK_IO && data[0]==0xa5);
    io=fixture(&m);m.missing_sync=1;assert(!lk_ufs_open_inherited(&host,&io));
    assert(lk_ufs_scsi_read(&host,2,tur,6,NULL,0)==LK_BLOCK_IO && !host.ready &&
           host.ocs==15 && host.stage==6 && !host.response && m.unpublished==1);
    io=fixture(&m);m.missing_acquire=1;assert(!lk_ufs_open_inherited(&host,&io));
    assert(lk_ufs_scsi_read(&host,2,tur,6,NULL,0)==LK_BLOCK_IO && !host.ready &&
           host.ocs==15 && !host.response && !m.unpublished);
    lk_u32 mode;io=fixture(&m);
    assert(!lk_xnu_platform_ufs("mediatek,mt6985-ufshci",0x112b0000,0x2300,&io,&mode));
    m.regs[0x28/4]=1;
    assert(lk_xnu_platform_ufs("mediatek,mt6985-ufshci",0x112b0000,0x2300,&io,&mode)==LK_BLOCK_UNSUPPORTED && !m.writes);
    assert(lk_xnu_platform_ufs_resource("qcom,ufs",0x112b0000,0x2300)==LK_BLOCK_UNSUPPORTED);
    link_tests(&m);scsi_tests(&m);write_tests(&m);power_tests(&m);
    free(data);direct_tests(&m);free(m.dma);free(m.device_dma);free(m.media);free(m.stable);
    puts("UFS DMA/ownership, MT6985 cold probe, SCSI response/sense formats, unit attention/readiness retries, request-sense, power activation, bounded writes/cache persistence and read-only default tests passed");
}
