/* SPDX-License-Identifier: GPL-3.0-or-later
 * Userspace HFS+ image population through the pinned libdmg-hfsplus API.
 * No mounts, block devices, privileged operations or firmware code patches.
 */
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <unistd.h>
#include <hfs/hfsplus.h>
#include <hfs/hfslib.h>
#include <abstractfile.h>

char endianness;
static const char *active_path;
static uint32_t active_index;
static void failed_entry(void)
{
    if (active_path) fprintf(stderr, "hfs-image: failed entry %u: %s\n", active_index, active_path);
}
static void die(const char *why) { fprintf(stderr, "hfs-image: %s\n", why); exit(1); }
struct image_mapping { unsigned char *bytes; size_t length; int fd; };
static int image_read(io_func *io, off_t offset, size_t size, void *buffer)
{
    struct image_mapping *m=io->data;
    if (offset < 0 || (uint64_t)offset > m->length || size > m->length-(uint64_t)offset)
        die("image read out of bounds");
    memcpy(buffer, m->bytes+offset, size);
    return TRUE;
}
static int image_write(io_func *io, off_t offset, size_t size, void *buffer)
{
    struct image_mapping *m=io->data;
    if (offset < 0 || (uint64_t)offset > m->length || size > m->length-(uint64_t)offset)
        die("image write out of bounds");
    memcpy(m->bytes+offset, buffer, size);
    return TRUE;
}
static void image_close(io_func *io)
{
    struct image_mapping *m=io->data;
    if (msync(m->bytes, m->length, MS_SYNC)) die("cannot sync image");
    if (munmap(m->bytes, m->length) || close(m->fd)) die("cannot close image");
    free(m); free(io);
}
static io_func *image_open(const char *path)
{
    int fd=open(path, O_RDWR|O_NOFOLLOW);
    struct stat info;
    if (fd < 0 || flock(fd, LOCK_EX|LOCK_NB) || fstat(fd, &info) ||
        !S_ISREG(info.st_mode) || info.st_nlink != 1 || info.st_size < 1024*1024 ||
        (uint64_t)info.st_size > SIZE_MAX) die("invalid or busy destination image");
    struct image_mapping *m=malloc(sizeof(*m));
    io_func *io=malloc(sizeof(*io));
    if (!m || !io) die("allocation failed");
    m->fd=fd; m->length=info.st_size;
    m->bytes=mmap(NULL, m->length, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    if (m->bytes == MAP_FAILED) die("cannot map destination image");
    *io=(io_func){.data=m, .read=image_read, .write=image_write, .close=image_close};
    return io;
}
static uint32_t le32(const unsigned char *p)
{ return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; }
static void exact(FILE *f, void *data, size_t n)
{ if (fread(data, 1, n, f) != n) die("truncated manifest"); }
static char *string(FILE *f, uint32_t n)
{
    if (n > 32768) die("manifest string too long");
    char *s = malloc((size_t)n+1);
    if (!s) die("allocation failed");
    exact(f, s, n);
    if (memchr(s, 0, n)) die("manifest contains embedded NUL");
    s[n] = 0;
    return s;
}
static void path_check(const char *p)
{
    if (p[0] != '/' || strlen(p) > 4096 || strstr(p, "//")) die("invalid image path");
    for (const char *at = p+1; *at; ) {
        const char *end = strchr(at, '/');
        size_t n = end ? (size_t)(end-at) : strlen(at);
        if ((n == 1 && at[0] == '.') || (n == 2 && !memcmp(at, "..", 2))) die("image path traversal");
        if (!end) break;
        at = end+1;
    }
}
int main(int argc, char **argv)
{
    if (argc != 3) die("usage: hfs-image IMAGE MANIFEST");
    struct stat st;
    if (lstat(argv[1], &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size < 1024*1024)
        die("destination must be a single regular image file");
    FILE *manifest = fopen(argv[2], "rb");
    if (!manifest) die("cannot open manifest");
    unsigned char header[16]; exact(manifest, header, sizeof(header));
    if (memcmp(header, "YUKHFS01", 8) || le32(header+12)) die("invalid manifest header");
    uint32_t count = le32(header+8);
    if (!count || count > 1000000) die("invalid manifest count");
    atexit(failed_entry);
    const uint16_t endian_probe=1;
    endianness=*(const unsigned char *)&endian_probe ? IS_LITTLE_ENDIAN : IS_BIG_ENDIAN;
    io_func *io = image_open(argv[1]);
    if (!io) die("cannot open image");
    Volume *volume = openVolume(io);
    if (!volume) die("invalid HFS image");
    hfs_setsilence(1);
    for (uint32_t i = 0; i < count; ++i) {
        unsigned char raw[32]; exact(manifest, raw, sizeof(raw));
        uint32_t kind=le32(raw), uid=le32(raw+4), gid=le32(raw+8), mode=le32(raw+12);
        uint32_t plen=le32(raw+16), slen=le32(raw+20), mtime=le32(raw+24);
        if (le32(raw+28) || mode > 07777 || kind < 1 || kind > 3) die("invalid manifest entry");
        char *path=string(manifest, plen), *source=string(manifest, slen);
        active_path=path; active_index=i+1;
        path_check(path);
        HFSPlusCatalogRecord *record=getRecordFromPath3(path, volume, NULL, NULL, TRUE, FALSE, kHFSRootFolderID);
        if (kind == 1) {
            if (!record && !newFolder(path, volume)) die("cannot create directory");
        } else {
            if (record) die("image entry already exists");
            if (kind == 2) {
                int fd=open(source, O_RDONLY|O_NOFOLLOW);
                if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) die("invalid regular source file");
                FILE *input=fdopen(fd, "rb");
                if (!input) die("cannot read source file");
                AbstractFile *file=createAbstractFileFromFile(input);
                if (!file || !add_hfs(volume, file, path)) die("cannot add file");
            } else if (!makeSymlink(path, source, volume)) die("cannot create symlink");
        }
        free(record);
        record=getRecordFromPath3(path, volume, NULL, NULL, TRUE, FALSE, kHFSRootFolderID);
        if (!record) die("image entry missing after write");
        HFSPlusBSDInfo info={.ownerID=uid, .groupID=gid,
            .fileMode=(uint16_t)(mode | (kind==1 ? S_IFDIR : kind==2 ? S_IFREG : S_IFLNK))};
        if (record->recordType == kHFSPlusFolderRecord && kind == 1) {
            HFSPlusCatalogFolder *folder=(void *)record;
            folder->permissions=info;
            folder->contentModDate=mtime;
            folder->attributeModDate=mtime;
        } else if (record->recordType == kHFSPlusFileRecord && kind != 1) {
            HFSPlusCatalogFile *file=(void *)record;
            file->permissions=info;
            file->contentModDate=mtime;
            file->attributeModDate=mtime;
        } else die("image entry type mismatch");
        if (!updateCatalog(volume, record)) die("cannot update image metadata");
        free(record); active_path=NULL; free(path); free(source);
        if ((i+1)%1000==0) fprintf(stderr, "hfs-image: %u/%u entries\n", i+1, count);
    }
    if (fgetc(manifest) != EOF) die("trailing manifest data");
    fclose(manifest); closeVolume(volume); CLOSE(io);
    printf("HFS+ image populated: %u entries\n", count);
    return 0;
}
