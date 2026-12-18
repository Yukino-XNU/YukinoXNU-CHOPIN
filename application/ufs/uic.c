/* Standard UFSHCI UIC command engine; clock/PHY policy is SoC-owned. */
#include <lk/ufs.h>
#include <lk/memory.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
#define UIC_TIMEOUT_US 500000U
int lk_ufs_uic(const struct lk_dma_io *io,lk_u32 command,lk_u32 argument,lk_u32 value,
               struct lk_ufs_uic_result *out)
{
    if(!out)return LK_BLOCK_INVALID;
    memset(out,0,sizeof(*out));out->command=command;out->argument=argument;
    if(!io || !io->read32 || !io->write32 || !io->time_us)return LK_BLOCK_INVALID;
    if(command!=1 && command!=2 && command!=3 && command!=4 && command!=0x16 && command!=0x18)return LK_BLOCK_UNSUPPORTED;
    int power=command==2 && (argument>>16)==0x1571;
    if(io->read32(io->context,0x34)!=1 || io->read32(io->context,0x30)==0xffffffffU || io->read32(io->context,0x58) ||
        io->read32(io->context,0x78))return LK_BLOCK_BUSY;
    /* Never steal another owner's UIC completion. The caller first quiesces IE. */
    if(io->read32(io->context,0x24)&0x400)return LK_BLOCK_BUSY;
    lk_u64 start=io->time_us(io->context);
    while(!(io->read32(io->context,0x30)&8))
        if(io->time_us(io->context)-start>=UIC_TIMEOUT_US)return LK_BLOCK_TIMEOUT;
    lk_u32 complete=0x400U|(command==0x18 ? 0x20U:power ? 0x10U:0);
    if(io->read32(io->context,0x20)&0x70884U)return LK_BLOCK_IO;
    io->write32(io->context,0x20,complete);
    io->write32(io->context,0x94,argument);
    io->write32(io->context,0x98,0);
    io->write32(io->context,0x9c,value);
    io->write32(io->context,0x90,command);
    start=io->time_us(io->context);
    int error=0;
    for(;;){
        out->interrupts=io->read32(io->context,0x20);
        out->status=io->read32(io->context,0x30);
        lk_u32 fatal=out->interrupts&0x70884U;
        if(fatal&4){
            for(unsigned i=0;i<5;++i)out->errors[i]=io->read32(io->context,0x38+i*4);
            /* LINK_STARTUP intentionally causes LINERESET (Linux ufshcd).
             * Only that PA generic indication is benign: never mask a DL
             * replay/PA_INIT error, any other layer error, or a fatal HCI bit. */
            if(command==0x16 && fatal==4 &&
               (out->errors[0]&0x8000001fU)==0x80000010U &&
               !(out->errors[1]&0xffffU) && !(out->errors[2]&7) &&
               !(out->errors[3]&0x7f) && !(out->errors[4]&1)){
                io->write32(io->context,0x20,4);fatal=0;
            }
        }
        if(fatal){error=LK_BLOCK_IO;break;}
        if(power && (out->interrupts&0x400) && (io->read32(io->context,0x98)&255)){
            error=LK_BLOCK_IO;break;
        }
        if((out->interrupts&complete)==complete)break;
        if(io->time_us(io->context)-start>=UIC_TIMEOUT_US){error=LK_BLOCK_TIMEOUT;break;}
    }
    out->result=io->read32(io->context,0x98)&255;
    out->value=io->read32(io->context,0x9c);
    if(!error && (out->result || ((command==0x18 || power) && ((out->status>>8)&7)!=1)))error=LK_BLOCK_IO;
    /* Preserve error bits for the diagnostic path. */
    io->write32(io->context,0x20,out->interrupts&complete);
    return error;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
