#pragma once
#include <cassert>
using IOReturn = int;
enum IODirection { kIODirectionIn = 1, kIODirectionOut = 2 };
constexpr IOReturn kIOReturnSuccess = 0;
class IOMemoryDescriptor {
public:
    int prepares=0, completes=0, wired=0, failure=0;
    IODirection direction=kIODirectionIn;
    IOReturn prepare(IODirection dir)
    {
        ++prepares; direction=dir;
        if (failure) return failure;
        ++wired; return 0;
    }
    IOReturn complete(IODirection dir)
    {
        assert(wired && dir==direction);
        --wired; ++completes; return 0;
    }
};
