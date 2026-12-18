#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include <lk/virtio_block.h>
#include <lk/endian.h>

static unsigned char media[128*4096], scratch[8192];
static int reads;
static unsigned media_sector=4096;
static int read_media(void *unused, lk_u64 lba, lk_u32 count, void *out)
{ (void)unused; ++reads; if (lba>=128 || count>128-lba) return LK_BLOCK_IO; memcpy(out,media+lba*media_sector,count*media_sector); return 0; }
static int write_media(void *unused,lk_u64 lba,lk_u32 count,const void *input)
{(void)unused;if(lba>=128 || count>128-lba)return LK_BLOCK_IO;memcpy(media+lba*media_sector,input,count*media_sector);return 0;}
static void le32(unsigned char *p,lk_u32 v) { for(unsigned i=0;i<4;++i)p[i]=v>>(8*i); }
static void le64(unsigned char *p,lk_u64 v) { for(unsigned i=0;i<8;++i)p[i]=v>>(8*i); }
static void seal(void)
{
    unsigned char *h=media+media_sector;
    lk_u64 bytes=(lk_u64)lk_read_le32(h+80)*lk_read_le32(h+84);
    if(bytes<=sizeof(media)-2*media_sector)
        le32(h+88,(lk_u32)crc32(0,media+2*media_sector,(unsigned)bytes));
    le32(h+16,0);le32(h+16,(lk_u32)crc32(0,h,lk_read_le32(h+12)));
}
static void gpt_fixture(void)
{
    media_sector=4096;
    memset(media,0,sizeof(media)); unsigned char *h=media+4096,*e=media+8192;
    memcpy(h,"EFI PART",8);le32(h+8,0x10000);le32(h+12,92);
    le64(h+24,1);le64(h+32,127);le64(h+40,6);le64(h+48,122);
    le64(h+72,2);le32(h+80,128);le32(h+84,128);
    memset(e,0xa2,16);memset(e+16,0xbb,16);le64(e+32,8);le64(e+40,64);
    const char *name="yukinoxnu";for(unsigned i=0;name[i];++i)e[56+2*i]=name[i];seal();
}
static void backup_fixture(void)
{
    unsigned char *h=media+127*4096;
    memcpy(media+123*4096,media+8192,128*128);memcpy(h,media+4096,4096);
    le64(h+24,127);le64(h+32,1);le64(h+72,123);
    le32(h+16,0);le32(h+16,(lk_u32)crc32(0,h,92));
}
static void test_gpt_compatibility(void)
{
    struct lk_block d={NULL,128,4096,read_media,NULL,NULL};
    struct lk_gpt_partition p;struct lk_gpt_report report;
    gpt_fixture();le64(media+4096+32,126);seal();
    assert(!lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report) &&
        !report.used_backup && report.primary.table_valid && !report.backup.stage);
    /* Vendor metadata partitions may describe GPT-reserved blocks. They
     * do not invalidate an independently bounded requested root partition. */
    unsigned char *e=media+8192+128;memset(e,0,128);e[0]=1;e[56]='p';e[58]='g';
    le64(e+32,0);le64(e+40,5);seal();
    assert(!lk_gpt_find(&d,"yukinoxnu",scratch,sizeof(scratch),&p) && p.first==8 && p.count==57);
    /* UTF-16 names end at NUL; remaining field bytes are unused. */
    media[8192+56+2*11]='x';seal();
    assert(!lk_gpt_find(&d,"yukinoxnu",scratch,sizeof(scratch),&p));
    gpt_fixture();backup_fixture();media[4096+32]^=1;
    assert(!lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report) && report.used_backup &&
        !strcmp(report.primary.stage,"header-crc") && !strcmp(report.backup.stage,"ready"));
    gpt_fixture();backup_fixture();media[4096]=0;
    assert(!lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report) && report.used_backup);
    gpt_fixture();backup_fixture();media[8192+16]^=1;
    assert(!lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report) && report.used_backup &&
        !strcmp(report.primary.stage,"table-crc"));
    media[127*4096+16]^=1;
    assert(lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report)==LK_BLOCK_INVALID && !p.count &&
        !strcmp(report.primary.stage,"table-crc") && !strcmp(report.backup.stage,"header-crc"));
    gpt_fixture();backup_fixture();media[8192+56]='z';seal();
    assert(lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report)==LK_BLOCK_NOT_FOUND &&
        report.primary.table_valid && !report.backup.stage && !p.count);
    gpt_fixture();backup_fixture();le64(media+8192+40,127);seal();
    assert(lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report)==LK_BLOCK_INVALID &&
        !strcmp(report.primary.stage,"partition-bounds") && !report.backup.stage && !p.count);
    gpt_fixture();backup_fixture();memcpy(media+8192+128,media+8192,128);seal();
    assert(lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report)==LK_BLOCK_INVALID &&
        !strcmp(report.primary.stage,"duplicate-name") && !report.backup.stage && !p.count);
    /* Also exercise 512-byte sectors and a partially filled table block. */
    gpt_fixture();memmove(media+512,media+4096,4096);memmove(media+1024,media+8192,128*128);
    media_sector=512;d.size=512;
    le64(media+512+40,34);le64(media+512+48,94);
    le64(media+1024+32,36);le64(media+1024+40,92);seal();
    assert(!lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report) && p.first==36 && p.count==57);
    le32(media+512+80,3);seal();media[1024+384]=0xff;
    assert(!lk_gpt_find(&d,"yukinoxnu",scratch,sizeof(scratch),&p));
    media[1024+127]^=1;
    assert(lk_gpt_find_report(&d,"yukinoxnu",scratch,sizeof(scratch),&p,&report)==LK_BLOCK_INVALID && !p.count);
    media_sector=4096;
}
static void test_gpt(void)
{
    struct lk_block d={NULL,128,4096,read_media,NULL,NULL};struct lk_gpt_partition p;
    gpt_fixture(); assert(!lk_gpt_find(&d,"yukinoxnu",scratch,sizeof(scratch),&p));assert(p.first==8 && p.count==57);
    assert(lk_gpt_find(&d,"yukino",scratch,sizeof(scratch),&p)==LK_BLOCK_NOT_FOUND && !p.count);
    media[4096+20]=1;assert(lk_gpt_find(&d,"yukinoxnu",scratch,sizeof(scratch),&p)==LK_BLOCK_INVALID);
    gpt_fixture();media[8192+16]^=1;assert(lk_gpt_find(&d,"yukinoxnu",scratch,sizeof(scratch),&p)==LK_BLOCK_INVALID);
    gpt_fixture();le64(media+8192+40,127);seal();assert(lk_gpt_find(&d,"yukinoxnu",scratch,sizeof(scratch),&p)==LK_BLOCK_INVALID);
    gpt_fixture();memcpy(media+8192+128,media+8192,128);seal();assert(lk_gpt_find(&d,"yukinoxnu",scratch,sizeof(scratch),&p)==LK_BLOCK_INVALID);
    gpt_fixture();le32(media+4096+80,0xffffffff);seal();assert(lk_gpt_find(&d,"yukinoxnu",scratch,sizeof(scratch),&p)==LK_BLOCK_INVALID);
    for(unsigned i=0;i<sizeof(media);++i)media[i]=(unsigned char)(i*17);
    unsigned char data[9000]; reads=0;
    assert(!lk_block_read_bytes(&d,4090,sizeof(data),data,scratch,sizeof(scratch)));
    assert(!memcmp(data,media+4090,sizeof(data)) && reads==3);
    reads=0;assert(!lk_block_read_bytes(&d,0,8192,data,scratch,sizeof(scratch)) && reads==1);
    assert(lk_block_read_bytes(&d,sizeof(media)-1,2,data,scratch,sizeof(scratch))==LK_BLOCK_INVALID);
    assert(lk_block_write_bytes(&d,512,512,data,scratch,sizeof(scratch))==LK_BLOCK_READ_ONLY);
    d.write=write_media;memset(media,0xa5,sizeof(media));memset(data,0x3c,sizeof(data));
    assert(!lk_block_write_bytes(&d,512,512,data,scratch,sizeof(scratch)));
    for(unsigned i=0;i<4096;++i)assert(media[i]==(i>=512 && i<1024 ? 0x3c:0xa5));
    assert(!lk_block_write_bytes(&d,4090,sizeof(data),data,scratch,sizeof(scratch)));
    assert(!memcmp(media+4090,data,sizeof(data)) && media[4089]==0xa5 && media[13090]==0xa5);
    assert(lk_block_write_bytes(&d,sizeof(media)-1,2,data,scratch,sizeof(scratch))==LK_BLOCK_INVALID);
}

struct model {
    unsigned char *dma;
    lk_u64 physical, ticks;
    lk_u32 regs[128], feature_bank, driver_bank, low_features;
    int hang,bad_completion,notifications;
};
static void *dma_pointer(struct model *m,lk_u64 p,lk_u32 count)
{ assert(p>=m->physical && p-m->physical<=LK_VIRTIO_DMA_BYTES && count<=LK_VIRTIO_DMA_BYTES-(p-m->physical));return m->dma+(p-m->physical); }
static lk_u32 mmio_read(void *context,lk_u32 r)
{
    struct model *m=context;assert(r%4==0 && r<sizeof(m->regs));
    return r==0x10 ? (m->feature_bank ? 1:m->low_features):m->regs[r/4];
}
static void mmio_write(void *context,lk_u32 r,lk_u32 n)
{
    struct model *m=context;assert(r%4==0 && r<sizeof(m->regs));
    if(r==0x14)m->feature_bank=n;
    else if(r==0x24)m->driver_bank=n;
    else if(r==0x20){assert(n==(m->driver_bank ? 1:(m->low_features&((1U<<5)|(1U<<9)))));}
    else m->regs[r/4]=n;
    if(r!=0x50)return;
    ++m->notifications;if(m->hang)return;
    assert(n==0 && m->regs[0x44/4]==1 && m->regs[0x70/4]==15);
    lk_u64 addresses[3]={(lk_u64)m->regs[0x84/4]<<32|m->regs[0x80/4],(lk_u64)m->regs[0x94/4]<<32|m->regs[0x90/4],(lk_u64)m->regs[0xa4/4]<<32|m->regs[0xa0/4]};
    unsigned char *desc=dma_pointer(m,addresses[0],128),*avail=dma_pointer(m,addresses[1],22),*used=dma_pointer(m,addresses[2],68);
    unsigned index=avail[2]|(unsigned)avail[3]<<8,old=used[2]|(unsigned)used[3]<<8;
    assert((unsigned short)(old+1)==index && avail[0]==1);
    assert((avail[4+(old%8)*2]|avail[5+(old%8)*2])==0);
    assert(lk_read_le32(desc+8)==16 && desc[12]==1);
    unsigned char *request=dma_pointer(m,lk_read_le64(desc),16);
    lk_u32 type=lk_read_le32(request);lk_u64 sector=lk_read_le64(request+8);
    assert(type==0 || type==1 || type==4);
    lk_u32 length=lk_read_le32(desc+24);
    unsigned char *data=dma_pointer(m,lk_read_le64(desc+16),length);
    unsigned char *status=dma_pointer(m,lk_read_le64(desc+32),1);
    assert(*status==255 && desc[44]==2 && lk_read_le32(desc+40)==1);
    if(type!=4){assert(length%512==0 && sector*512+length<=sizeof(media));assert(desc[14]==1 && desc[30]==2);
        if(type==0){assert(desc[28]==3);memcpy(data,media+sector*512,length);}
        else {assert(desc[28]==1);memcpy(media+sector*512,data,length);}}
    else assert(desc[14]==2);
    *status=0;le32(used+4+(old%8)*8,m->bad_completion ? 4:0);le32(used+8+(old%8)*8,type==0 ? length+1:1);
    used[2]=index;used[3]=index>>8;
}
static lk_u64 ticks(void *context){struct model *m=context;return m->ticks+=100000;}
static void sync_dma(void *c,lk_u32 o,lk_u32 n,int cpu){(void)c;(void)cpu;assert(o<=LK_VIRTIO_DMA_BYTES && n<=LK_VIRTIO_DMA_BYTES-o);}
static void init_model(struct model *m)
{
    memset(m,0,sizeof(*m));m->physical=0x140000000ULL;m->dma=calloc(1,LK_VIRTIO_DMA_BYTES);assert(m->dma);
    m->regs[0]=0x74726976;m->regs[1]=2;m->regs[2]=2;m->regs[0x34/4]=8;m->regs[0x100/4]=sizeof(media)/512;m->low_features=1U<<9;
}
static struct lk_dma_io callbacks(struct model *m)
{ return (struct lk_dma_io){m,mmio_read,mmio_write,ticks,sync_dma,m->dma,m->physical,LK_VIRTIO_DMA_BYTES}; }
static void test_virtio(void)
{
    struct model m;init_model(&m);struct lk_dma_io io=callbacks(&m);struct lk_virtio_block v;struct lk_block d;
    assert(!lk_virtio_block_open(&v,&io,&d) && d.write && d.count==sizeof(media)/512);
    unsigned char a[512],b[512];memset(a,0x5b,sizeof(a));
    assert(!d.write(d.context,3,1,a));assert(!d.read(d.context,3,1,b) && !memcmp(a,b,512));assert(!d.flush(d.context));
    for(unsigned i=0;i<65540;++i)assert(!d.read(d.context,3,1,b));
    assert(!memcmp(a,b,512));
    m.hang=1;assert(d.read(d.context,3,1,b)==LK_BLOCK_TIMEOUT && !v.ready);
    int n=m.notifications;assert(d.read(d.context,3,1,b)==LK_BLOCK_INVALID && m.notifications==n);free(m.dma);
    init_model(&m);m.low_features|=1U<<5;io=callbacks(&m);assert(!lk_virtio_block_open(&v,&io,&d) && !d.write);free(m.dma);
    init_model(&m);m.regs[0x70/4]=15;io=callbacks(&m);assert(lk_virtio_block_open(&v,&io,&d)==LK_BLOCK_BUSY && !d.read);free(m.dma);
    init_model(&m);io=callbacks(&m);assert(!lk_virtio_block_open(&v,&io,&d));m.bad_completion=1;assert(d.read(d.context,0,1,b)==LK_BLOCK_IO && !v.ready);free(m.dma);
}
int main(void){test_gpt();test_gpt_compatibility();test_virtio();puts("block/GPT/virtio: CRCs, GPT compatibility/backup/diagnostics, boundaries, real ring protocol, 64-bit DMA, index wrap and timeout ownership passed");}
