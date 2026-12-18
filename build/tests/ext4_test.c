#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include <lk/ext4.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct disk {FILE *file;lk_u64 bytes;unsigned calls;int fail;};
static int read_disk(void *context,lk_u64 offset,unsigned bytes,void *out)
{
    struct disk *d=context;assert(offset<=d->bytes && bytes<=d->bytes-offset);
    if(d->fail && ++d->calls==(unsigned)d->fail)return LK_BLOCK_IO;
    return fseeko(d->file,(off_t)offset,SEEK_SET) || fread(out,1,bytes,d->file)!=bytes ? LK_BLOCK_IO:0;
}
int main(int argc,char **argv)
{
    assert(argc>=4);struct disk disk={.file=fopen(argv[1],"rb")};assert(disk.file);
    assert(!fseeko(disk.file,0,SEEK_END));disk.bytes=ftello(disk.file);
    if(argc>4)disk.fail=atoi(argv[4]);
    struct lk_ext4 f;struct lk_ext4_io io={&disk,disk.bytes,read_disk};
    int e=lk_ext4_open(&f,&io);unsigned char out[8194],expected[8193];unsigned used=999;
    memset(out,0xa5,sizeof(out));
    if(!e)e=lk_ext4_file(&f,argv[2],out+1,8192,&used);
    assert(out[0]==0xa5 && out[8193]==0xa5);
    if(!strcmp(argv[3],"reject")){assert(e && (used==0 || used==999));fclose(disk.file);return 0;}
    if(e){fprintf(stderr,"ext4 error=%d dirty=%u\n",e,f.needs_recovery);return 1;}
    FILE *want=fopen(argv[3],"rb");assert(want);
    unsigned n=(unsigned)fread(expected,1,sizeof(expected),want);assert(!ferror(want));fclose(want);
    assert(n==used && !memcmp(out+1,expected,n));
    /* Every filesystem read failure propagates, including after partial data. */
    unsigned count=disk.calls;
    if(!disk.fail){
        disk.calls=0; /* Count a normal run to enumerate each failing read. */
        disk.fail=0x7fffffff;assert(!lk_ext4_open(&f,&io));assert(!lk_ext4_file(&f,argv[2],out+1,8192,&used));count=disk.calls;
        for(unsigned i=1;i<=count;++i){disk.calls=0;disk.fail=(int)i;used=999;
            e=lk_ext4_open(&f,&io);if(!e)e=lk_ext4_file(&f,argv[2],out+1,8192,&used);
            assert(e==LK_BLOCK_IO && (used==0 || used==999));}
    }
    fclose(disk.file);printf("ext4 verified file bytes=%u fault sites=%u\n",n,count);return 0;
}
