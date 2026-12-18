/* Minimal ext4 reader for immutable board configuration, not a filesystem
 * driver. Format: kernel.org/doc/html/latest/filesystems/ext4/ . */
#include <lk/ext4.h>
#include <lk/endian.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
static unsigned u16(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
static unsigned crc(unsigned v,const void *data,unsigned size)
{
    const unsigned char *p=data;
    while(size--){v^=*p++;for(unsigned i=0;i<8;++i)v=(v>>1)^(0x82f63b78U&-(v&1));}
    return v;
}
static unsigned number_crc(unsigned seed,unsigned value)
{
    unsigned char b[4];for(unsigned i=0;i<4;++i)b[i]=(unsigned char)(value>>(8*i));
    return crc(seed,b,4);
}
static int read_at(struct lk_ext4 *f,lk_u64 at,unsigned size,void *out)
{
    if(at>f->io.bytes || size>f->io.bytes-at)return LK_BLOCK_INVALID;
    return f->io.read(f->io.context,at,size,out);
}
static int block(struct lk_ext4 *f,lk_u64 n)
{
    if(n<f->first_data || n>=f->blocks)return LK_BLOCK_INVALID;
    return read_at(f,n*f->block_size,f->block_size,f->scratch);
}
int lk_ext4_open(struct lk_ext4 *f,const struct lk_ext4_io *io)
{
    if(!f || !io || !io->read || io->bytes<2048)return LK_BLOCK_INVALID;
    *f=(struct lk_ext4){.io=*io};
    int e=read_at(f,1024,1024,f->scratch);if(e)return e;
    const unsigned char *s=f->scratch;
    if(u16(s+56)!=0xef53 || lk_read_le32(s+76)>1 || lk_read_le32(s+72)!=0)return LK_BLOCK_UNSUPPORTED;
    unsigned log=lk_read_le32(s+24);if(log>2 || lk_read_le32(s+28)!=log)return LK_BLOCK_UNSUPPORTED;
    f->block_size=1024U<<log;f->first_data=lk_read_le32(s+20);
    f->incompat=lk_read_le32(s+96);unsigned ro=lk_read_le32(s+100);
    /* FILETYPE, RECOVER (reported, never replayed), EXTENTS, 64BIT,
     * FLEX_BG, CSUM_SEED, LARGEDIR. Reject META_BG, inline and encryption. */
    if(f->incompat&~(2U|4U|0x40U|0x80U|0x200U|0x2000U|0x4000U) || ro&0x200U)return LK_BLOCK_UNSUPPORTED;
    f->needs_recovery=!!(f->incompat&4U) || !(u16(s+58)&1U);
    if(u16(s+58)&2U)return LK_BLOCK_IO;
    f->metadata_csum=!!(ro&0x400U);
    if(f->metadata_csum && (s[373]!=1 || crc(~0U,s,1020)!=lk_read_le32(s+1020)))return LK_BLOCK_IO;
    f->checksum_seed=f->incompat&0x2000U ? lk_read_le32(s+624):crc(~0U,s+104,16);
    f->blocks=lk_read_le32(s+4);
    if(f->incompat&0x80U)f->blocks|=(lk_u64)lk_read_le32(s+336)<<32;
    unsigned per=lk_read_le32(s+32);f->inodes_per_group=lk_read_le32(s+40);f->inodes=lk_read_le32(s);
    f->inode_size=lk_read_le32(s+76) ? u16(s+88):128;
    f->desc_size=f->incompat&0x80U ? u16(s+254):32;
    if(f->first_data!=(log ? 0U:1U) || !per || per>f->block_size*8 ||
       !f->inodes_per_group || f->inodes_per_group>f->block_size*8 || !f->inodes ||
       f->inode_size<128 || f->inode_size>f->block_size || (f->inode_size&(f->inode_size-1)) ||
       (f->desc_size!=32 && f->desc_size!=64) || ((f->incompat&0x80U) && f->desc_size!=64) ||
       f->blocks<=f->first_data || f->blocks>io->bytes/f->block_size)return LK_BLOCK_INVALID;
    lk_u64 groups=(f->blocks-f->first_data+per-1)/per;
    if(groups>0xffffffffU || (lk_u64)f->inodes>groups*f->inodes_per_group)return LK_BLOCK_INVALID;
    f->groups=(unsigned)groups;return 0;
}
struct inode {lk_u64 size;unsigned flags,seed;unsigned char map[60];unsigned mode;};
static int inode(struct lk_ext4 *f,unsigned ino,struct inode *out)
{
    if(!ino || ino>f->inodes)return LK_BLOCK_INVALID;
    unsigned group=(ino-1)/f->inodes_per_group;
    if(group>=f->groups)return LK_BLOCK_INVALID;
    int e=read_at(f,(lk_u64)(f->first_data+1)*f->block_size+(lk_u64)group*f->desc_size,f->desc_size,f->scratch);
    if(e)return e;
    unsigned char *s=f->scratch;
    if(f->metadata_csum){
        unsigned expected=u16(s+30);s[30]=s[31]=0;
        if((crc(number_crc(f->checksum_seed,group),s,f->desc_size)&65535)!=expected)return LK_BLOCK_IO;
    }
    lk_u64 table=lk_read_le32(s+8);if(f->desc_size==64)table|=(lk_u64)lk_read_le32(s+40)<<32;
    lk_u64 index=(ino-1)%f->inodes_per_group,table_bytes=(lk_u64)f->inodes_per_group*f->inode_size;
    if(!table || table>=f->blocks || table_bytes>(f->blocks-table)*f->block_size)return LK_BLOCK_INVALID;
    e=read_at(f,table*f->block_size+index*f->inode_size,f->inode_size,s);if(e)return e;
    unsigned seed=number_crc(number_crc(f->checksum_seed,ino),lk_read_le32(s+100));
    if(f->metadata_csum){
        unsigned expected=u16(s+124),mask=65535;
        s[124]=s[125]=0;
        if(f->inode_size>128 && u16(s+128)>=4){expected|=u16(s+130)<<16;mask=~0U;s[130]=s[131]=0;}
        if((crc(seed,s,f->inode_size)&mask)!=expected)return LK_BLOCK_IO;
    }
    struct inode i={.mode=u16(s),.flags=lk_read_le32(s+32),.seed=seed,
        .size=lk_read_le32(s+4)|(lk_u64)lk_read_le32(s+108)<<32};
    if((i.mode&0xf000)!=0x4000 && (i.mode&0xf000)!=0x8000)return LK_BLOCK_UNSUPPORTED;
    if(i.flags&(4U|0x800U|0x10000000U))return LK_BLOCK_UNSUPPORTED;
    for(unsigned n=0;n<60;++n)i.map[n]=s[40+n];
    *out=i;return 0;
}
static int mapping(struct lk_ext4 *f,const struct inode *in,unsigned logical,lk_u64 *physical)
{
    if(!(in->flags&0x80000U)){
        if(logical<12)*physical=lk_read_le32(in->map+logical*4);
        else {
            if(logical-12>=f->block_size/4)return LK_BLOCK_UNSUPPORTED;
            lk_u64 indirect=lk_read_le32(in->map+48);if(!indirect){*physical=0;return 0;}
            int e=block(f,indirect);if(e)return e;
            *physical=lk_read_le32(f->scratch+(logical-12)*4);
        }
        return *physical<f->blocks ? 0:LK_BLOCK_INVALID;
    }
    const unsigned char *s=in->map;unsigned bytes=60,depth=u16(s+6);
    if(depth>5)return LK_BLOCK_INVALID;
    for(unsigned level=0;;++level){
        unsigned entries=u16(s+2),max=u16(s+4);
        if(u16(s)!=0xf30a || u16(s+6)!=depth || !max || max>(bytes-12)/12 || entries>max)return LK_BLOCK_INVALID;
        if(level && f->metadata_csum){unsigned tail=12+max*12;
            if(tail+4>bytes || crc(in->seed,s,tail)!=lk_read_le32(s+tail))return LK_BLOCK_IO;}
        const unsigned char *chosen=0;lk_u64 end=0;
        for(unsigned j=0;j<entries;++j){
            const unsigned char *p=s+12+j*12;unsigned start=lk_read_le32(p);
            if(j && start<end)return LK_BLOCK_INVALID;
            if(depth){end=(lk_u64)start+1;if(start<=logical)chosen=p;}
            else {
                unsigned raw=u16(p+4),len=raw>0x8000 ? raw-0x8000:raw;
                if(!len || (lk_u64)start+len>0x100000000ULL)return LK_BLOCK_INVALID;
                end=(lk_u64)start+len;
                lk_u64 first=(lk_u64)u16(p+6)<<32|lk_read_le32(p+8);
                if(!first || first>=f->blocks || len>f->blocks-first)return LK_BLOCK_INVALID;
                if(start<=logical && logical<end){
                    if(raw>0x8000)return LK_BLOCK_UNSUPPORTED;
                    *physical=first+logical-start;return 0;
                }
            }
        }
        if(!depth || !chosen){*physical=0;return 0;}
        lk_u64 next=lk_read_le32(chosen+4)|(lk_u64)u16(chosen+8)<<32;
        int e=block(f,next);if(e)return e;
        s=f->scratch;bytes=f->block_size;--depth;
    }
}
static int lookup(struct lk_ext4 *f,const struct inode *dir,const char *name,unsigned length,unsigned *found)
{
    if((dir->mode&0xf000)!=0x4000 || !dir->size || dir->size>1024*1024 || dir->size%f->block_size)return LK_BLOCK_UNSUPPORTED;
    unsigned result=0;
    for(unsigned n=0;n<dir->size/f->block_size;++n){
        lk_u64 physical;int e=mapping(f,dir,n,&physical);if(e)return e;
        if(!physical)return LK_BLOCK_INVALID;
        e=block(f,physical);if(e)return e;
        unsigned char *s=f->scratch;unsigned limit=f->block_size;
        /* Htree root/index blocks contain no candidate names except . and ..;
         * bounded linear lookup walks every leaf, without trusting index keys. */
        int index=!!(dir->flags&0x1000U) && ((n==0) || (!lk_read_le32(s) && u16(s+4)==f->block_size));
        if(index)continue;
        if(f->metadata_csum){
            unsigned tail=limit-12;
            if(lk_read_le32(s+tail) || u16(s+tail+4)!=12 || s[tail+6] || s[tail+7]!=0xde ||
               crc(dir->seed,s,tail)!=lk_read_le32(s+tail+8))return LK_BLOCK_IO;
            limit=tail;
        }
        for(unsigned at=0;at<limit;){
            if(limit-at<8)return LK_BLOCK_INVALID;
            unsigned ino=lk_read_le32(s+at),rec=u16(s+at+4);
            unsigned size=f->incompat&2U ? s[at+6]:u16(s+at+6);
            if(rec<8 || rec%4 || rec>limit-at || size>255 || size>rec-8)return LK_BLOCK_INVALID;
            if(ino){
                if(ino>f->inodes)return LK_BLOCK_INVALID;
                unsigned match=size==length;
                for(unsigned i=0;match && i<length;++i)if(s[at+8+i]!=(unsigned char)name[i])match=0;
                if(match){if(result)return LK_BLOCK_INVALID;result=ino;}
            }
            at+=rec;
        }
    }
    if(!result)return LK_BLOCK_NOT_FOUND;
    *found=result;return 0;
}
int lk_ext4_file(struct lk_ext4 *f,const char *path,void *output,unsigned capacity,unsigned *used)
{
    if(used)*used=0;
    if(!f || !f->io.read || !f->groups || !f->block_size || !path || !output || !used || !capacity || capacity>65536 || *path++!='/')return LK_BLOCK_INVALID;
    struct inode in;int e=inode(f,2,&in);if(e)return e;
    for(unsigned depth=0;;++depth){
        unsigned length=0;while(path[length] && path[length]!='/'){if(length==255)return LK_BLOCK_INVALID;++length;}
        if(depth==8 || !length || (length==1 && path[0]=='.') || (length==2 && path[0]=='.' && path[1]=='.'))return LK_BLOCK_INVALID;
        unsigned ino;e=lookup(f,&in,path,length,&ino);if(e)return e;
        e=inode(f,ino,&in);if(e)return e;
        path+=length;if(!*path)break;++path;
    }
    if((in.mode&0xf000)!=0x8000 || !in.size || in.size>capacity)return LK_BLOCK_UNSUPPORTED;
    unsigned char *out=output;
    for(unsigned at=0;at<in.size;){
        lk_u64 p;e=mapping(f,&in,at/f->block_size,&p);if(e)return e;
        unsigned n=(unsigned)in.size-at;if(n>f->block_size)n=f->block_size;
        /* Configuration holes are not valid factory data. */
        if(!p)return LK_BLOCK_INVALID;
        e=read_at(f,p*f->block_size,n,out+at);if(e)return e;at+=n;
    }
    *used=(unsigned)in.size;return 0;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
