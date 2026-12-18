/* Run the exact production Mach-O inspector on a build artifact, on the host. */
#include <lk/xnu.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    FILE *file = fopen(argv[1], "rb");
    if (!file) { perror(argv[1]); return 2; }
    if (fseek(file, 0, SEEK_END)) { fclose(file); return 2; }
    long size = ftell(file);
    if (size <= 0 || (unsigned long)size > LK_XNU_MAX_IMAGE || fseek(file, 0, SEEK_SET)) {
        fclose(file);
        return 2;
    }
    void *data = malloc((size_t)size);
    if (!data) { fclose(file); return 2; }
    size_t count = fread(data, 1, (size_t)size, file);
    int failed = ferror(file);
    if (fclose(file)) failed = 1;
    if (failed || count != (size_t)size) { free(data); return 2; }
    struct lk_xnu_image image;
    int status = lk_xnu_inspect(data, (lk_u64)size, &image);
    printf("{\"status\":%d,\"segments\":%u,\"virtual_base\":\"0x%016llx\","
           "\"memory_size\":%llu,\"entry\":\"0x%016llx\"}\n", status, image.count,
           (unsigned long long)image.virtual_base, (unsigned long long)image.size,
           (unsigned long long)image.entry);
    free(data);
    return status ? 1 : 0;
}
