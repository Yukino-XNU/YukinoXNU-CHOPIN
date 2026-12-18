#include <lk/xnu_user_memory.h>
#include <cstdio>

static int copy(IOMemoryDescriptor *md, IODirection direction, bool short_copy)
{
    YukinoUserMemory memory(md, direction);
    if (memory.status()) return memory.status();
    assert(!md || (md->wired && md->direction==direction));
    return short_copy ? -2 : 0;
}

int main()
{
    IOMemoryDescriptor input, output, failed;
    assert(!copy(&input,kIODirectionOut,false));
    assert(input.prepares==1 && input.completes==1 && !input.wired);
    assert(copy(&output,kIODirectionIn,true)==-2);
    assert(output.prepares==1 && output.completes==1 && !output.wired);
    failed.failure=-3;
    assert(copy(&failed,kIODirectionIn,false)==-3);
    assert(failed.prepares==1 && !failed.completes && !failed.wired);
    assert(!copy(nullptr,kIODirectionIn,false));
    {
        YukinoUserMemory first(&input,kIODirectionOut);
        {
            YukinoUserMemory nested(&input,kIODirectionOut);
            assert(input.wired==2);
        }
        assert(input.wired==1);
    }
    assert(input.prepares==3 && input.completes==3 && !input.wired);
    puts("XNU OOL memory: prepare/complete balanced for input, output, failure, short copy and nesting");
}
