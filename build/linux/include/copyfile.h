/* XNU installfile only requests COPYFILE_DATA, without Darwin metadata. */
#ifndef YUKINO_LINUX_COPYFILE_H
#define YUKINO_LINUX_COPYFILE_H
#include <errno.h>
#include <unistd.h>
#define COPYFILE_DATA 1
static int fcopyfile(int source, int destination, void *state, unsigned flags)
{
    char buffer[65536];
    ssize_t count;
    if (state || flags != COPYFILE_DATA) {
        errno = EINVAL;
        return -1;
    }
    for (;;) {
        count = read(source, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return count < 0 ? -1 : 0;
        for (ssize_t offset = 0; offset < count;) {
            ssize_t written = write(destination, buffer + offset, count - offset);
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
                return -1;
            offset += written;
        }
    }
}
#endif
