#define _GNU_SOURCE
#include <lk/xnu.h>
#include <lk/xnu_abi.h>
#include <lk/memory.h>
#include <lk/simplefb.h>
#include <lk/adt.h>
#include <lk/xnu_payload.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

/* Host-only proof for the real CHOPIN Mach-O.  No hardware access. */
int lk_simplefb_validate(const struct lk_framebuffer *fb) { (void)fb; return -1; }

static int read_file(const char *path, unsigned char **out, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return -1; }
    unsigned char *b = malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return -1; }
    fclose(f); *out = b; *size = (size_t)n; return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    unsigned char *kernel = 0; size_t kernel_size = 0;
    if (read_file(argv[1], &kernel, &kernel_size)) return 2;
    const lk_u64 bank = 0x100000000ULL, bank_size = 1024ULL * 1024 * 1024;
    const lk_u64 source = 0x110000000ULL;
    void *ram = mmap((void *)(lk_uptr)bank, bank_size, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (ram == MAP_FAILED) { perror("mmap"); return 2; }
    if ((lk_u64)kernel_size > 64ULL * 1024 * 1024) return 2;
    memcpy((void *)(lk_uptr)source, kernel, kernel_size);
    struct lk_memory_map map; memset(&map, 0, sizeof(map));
    map.banks[0] = (struct lk_memory_range){bank, bank_size}; map.bank_count = 1;
    map.reserved[0] = (struct lk_memory_range){source, kernel_size}; map.reserved_count = 1;
    if (lk_memory_finalize(&map)) { puts("FAIL memory map"); return 1; }
    struct lk_xnu_image image;
    if (lk_xnu_inspect(kernel, kernel_size, &image)) { puts("FAIL inspect"); return 1; }
    struct lk_xnu_boot boot;
    int status = lk_xnu_load((const void *)(lk_uptr)source, kernel_size, &map, bank, &boot);
    if (status) { printf("FAIL load status=%d\n", status); return 1; }
    int checked = 0;
    for (lk_u32 i = 0; i < image.count; ++i) {
        const struct lk_xnu_segment *s = &image.segments[i];
        const unsigned char *dst = (const unsigned char *)(lk_uptr)(bank + (s->address - image.virtual_base));
        if (memcmp(dst, kernel + s->file_offset, s->file_size)) {
            printf("FAIL segment %s\n", s->name); return 1;
        }
        for (lk_u64 j = s->file_size; j < s->size; ++j)
            if (dst[j]) { printf("FAIL BSS %s\n", s->name); return 1; }
        ++checked;
    }
    struct lk_adt_writer w;
    void *adt = (void *)(lk_uptr)(bank + LK_XNU_ADT_OFFSET);
    if (lk_adt_init(&w, adt, LK_ADT_MAX_SIZE) ||
        lk_adt_begin(&w, "device-tree") ||
        lk_adt_string(&w, "model", "YukinoXNU MT6893 (chopin)") ||
        lk_adt_begin(&w, "chosen") ||
        lk_adt_string(&w, "boot-args", "-v keepsyms=1") ||
        lk_adt_end(&w) || lk_adt_end(&w)) { puts("FAIL ADT build"); return 1; }
    lk_u32 adt_size = 0;
    if (lk_adt_finish(&w, &adt_size) || !adt_size || lk_adt_validate(adt, adt_size)) {
        puts("FAIL ADT validate"); return 1;
    }
    const void *model = 0; lk_u32 model_size = 0;
    if (lk_adt_lookup(adt, adt_size, "/", "model", &model, &model_size) ||
        model_size != sizeof("YukinoXNU MT6893 (chopin)")) { puts("FAIL ADT lookup"); return 1; }
    struct lk_xnu_boot_args args;
    struct lk_xnu_args_input in = {
        .virtual_base = image.virtual_base, .physical_base = bank,
        .memory_size = image.size, .actual_memory_size = bank_size,
        .top_of_kernel_data = bank + image.size, .adt_base = bank + LK_XNU_ADT_OFFSET,
        .adt_size = adt_size, .command_line = "-v keepsyms=1",
    };
    if (lk_xnu_build_args(&in, &args) || lk_xnu_check_args(&args)) {
        puts("FAIL BootArgs"); return 1;
    }
    printf("PASS real CHOPIN Mach-O load\n");
    printf("segments=%u virtual_base=0x%llx image_size=%llu entry=0x%llx physical_entry=0x%llx\n",
           image.count, (unsigned long long)image.virtual_base,
           (unsigned long long)image.size, (unsigned long long)image.entry,
           (unsigned long long)boot.entry);
    printf("ADT size=%u model=%s\n", adt_size, (const char *)model);
    printf("BootArgs revision=%u physical=0x%llx virtual=0x%llx memory=%llu adt=0x%llx\n",
           args.revision, (unsigned long long)args.physical_base,
           (unsigned long long)args.virtual_base,
           (unsigned long long)args.memory_size, (unsigned long long)args.device_tree);
    return 0;
}
