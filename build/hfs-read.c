/* SPDX-License-Identifier: GPL-3.0-or-later
 * Bounded read-only inspection through the pinned libdmg-hfsplus API. */
#define _FILE_OFFSET_BITS 64
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <hfs/hfsplus.h>

char endianness;
struct mapping { const unsigned char *bytes; size_t size; int fd; };
static void fail(const char *why) { fprintf(stderr,"hfs-read: %s\n",why);exit(1); }
static int read_image(io_func *io,off_t offset,size_t size,void *out)
{
    const struct mapping *m=io->data;
    if(offset<0 || (uint64_t)offset>m->size || size>m->size-(uint64_t)offset)fail("read outside image");
    memcpy(out,m->bytes+offset,size);return TRUE;
}
static int refuse_write(io_func *io __attribute__((unused)),off_t offset __attribute__((unused)),
                         size_t size __attribute__((unused)),void *data __attribute__((unused)))
{fail("library attempted a write through the read-only inspector");return FALSE;}
static void close_image(io_func *io)
{
    struct mapping *m=io->data;
    if(munmap((void *)m->bytes,m->size) || close(m->fd))fail("close failed");
}
int main(int argc,char **argv)
{
    if(argc<3 || argc>4)fail("usage: hfs-read IMAGE PATH [--stat|--list|HEAD_BYTES]");
    struct mapping m={.fd=open(argv[1],O_RDONLY|O_NOFOLLOW)};struct stat st;
    if(m.fd<0 || fstat(m.fd,&st) || !S_ISREG(st.st_mode) || st.st_size<4096 ||
       (uint64_t)st.st_size>SIZE_MAX)fail("invalid image");
    m.size=(size_t)st.st_size;m.bytes=mmap(NULL,m.size,PROT_READ,MAP_PRIVATE,m.fd,0);
    if(m.bytes==MAP_FAILED)fail("cannot map image");
    const uint16_t endian_probe=1;
    endianness=*(const unsigned char *)&endian_probe ? IS_LITTLE_ENDIAN:IS_BIG_ENDIAN;
    io_func io={.data=&m,.read=read_image,.write=refuse_write,.close=close_image};
    Volume *volume=openVolume(&io);if(!volume)fail("cannot open HFS volume");
    HFSPlusCatalogRecord *record=getRecordFromPath3(argv[2],volume,NULL,NULL,TRUE,FALSE,kHFSRootFolderID);
    if(!record)fail("required image path missing");
    HFSPlusBSDInfo *info=NULL;uint64_t length=0;
    if(record->recordType==kHFSPlusFileRecord){
        HFSPlusCatalogFile *file=(void *)record;info=&file->permissions;length=file->dataFork.logicalSize;
    }else if(record->recordType==kHFSPlusFolderRecord)info=&((HFSPlusCatalogFolder *)record)->permissions;
    else fail("unsupported catalog entry");
    if(argc==4 && !strcmp(argv[3],"--list")){
        if(record->recordType!=kHFSPlusFolderRecord)fail("directory required");
        CatalogRecordList *list=getFolderContents(((HFSPlusCatalogFolder *)record)->folderID,volume);
        unsigned count=0;puts("[");
        while(list){
            CatalogRecordList *next=list->next;
            if(count>=65536 || list->name.length>255)fail("directory exceeds inspection limit");
            if(list->record->recordType==kHFSPlusFileRecord || list->record->recordType==kHFSPlusFolderRecord){
                if(count++)puts(",");
                printf("{\"name\":\"");
                for(unsigned i=0;i<list->name.length;++i)printf("\\u%04x",list->name.unicode[i]);
                printf("\",\"directory\":%s}",list->record->recordType==kHFSPlusFolderRecord ? "true":"false");
            }
            free(list->record);free(list);list=next;
        }
        puts("\n]");
    }else if(argc==4 && !strcmp(argv[3],"--stat")){
        printf("{\"mode\":%u,\"uid\":%u,\"gid\":%u,\"size\":%"PRIu64"}\n",
               info->fileMode,info->ownerID,info->groupID,length);
    }else{
        if(record->recordType!=kHFSPlusFileRecord)fail("regular file required");
        uint64_t count=length;
        if(argc==4){char *end;unsigned long long head=strtoull(argv[3],&end,10);if(*end || !head)fail("invalid head size");if(head<count)count=head;}
        if(count>64*1024*1024)fail("read exceeds 64 MiB; request a bounded header");
        HFSPlusCatalogFile *file=(void *)record;
        io_func *data=openRawFile(file->fileID,&file->dataFork,record,volume);if(!data)fail("cannot open data fork");
        unsigned char buffer[65536];uint64_t at=0;
        while(at<count){size_t n=count-at>sizeof(buffer) ? sizeof(buffer):(size_t)(count-at);
            if(!READ(data,(off_t)at,n,buffer) || fwrite(buffer,1,n,stdout)!=n)fail("file read failed");
            at+=n;
        }
        CLOSE(data);
    }
    free(record);closeVolume(volume);close_image(&io);return 0;
}
