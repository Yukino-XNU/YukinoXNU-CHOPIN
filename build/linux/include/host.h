/* Declarations supplied by Linux libbsd; only for native build tools. */
#ifndef YUKINO_LINUX_HOST_H
#define YUKINO_LINUX_HOST_H
#include <stddef.h>
#include <sys/types.h>
extern size_t strlcat(char *, const char *, size_t);
extern size_t strlcpy(char *, const char *, size_t);
extern const char *getprogname(void);
extern void *setmode(const char *);
extern mode_t getmode(const void *, mode_t);
#endif
