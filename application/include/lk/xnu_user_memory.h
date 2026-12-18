#ifndef LK_XNU_USER_MEMORY_H
#define LK_XNU_USER_MEMORY_H

#include <IOKit/IOMemoryDescriptor.h>

/* IOUserClient supplies unwired OOL descriptors. readBytes/writeBytes require
 * prepare even for synchronous calls. Wire before taking service locks and
 * balance every successful prepare, including short-copy/error returns. */
class YukinoUserMemory {
    IOMemoryDescriptor *memory;
    IODirection direction;
    IOReturn result;
public:
    YukinoUserMemory(IOMemoryDescriptor *descriptor, IODirection dir)
        : memory(descriptor), direction(dir),
          result(descriptor ? descriptor->prepare(dir) : kIOReturnSuccess) {}
    ~YukinoUserMemory()
    {
        if (memory && result == kIOReturnSuccess) memory->complete(direction);
    }
    IOReturn status() const { return result; }
    YukinoUserMemory(const YukinoUserMemory &) = delete;
    YukinoUserMemory &operator=(const YukinoUserMemory &) = delete;
};

#endif
