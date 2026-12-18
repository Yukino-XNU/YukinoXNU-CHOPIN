#include <lk/xnu_swap.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    unsigned char state[LK_XNU_SWAP_BYTES]={0},update[LK_XNU_SWAP_BYTES]={0};
    lk_xnu_swap_put(update,0x50,1);
    lk_xnu_swap_put(update,0x104,1);
    lk_xnu_swap_put(update,0x54,42);
    lk_xnu_swap_put(update,0x64,123);
    lk_xnu_swap_merge(state,update);
    assert(lk_xnu_swap_get(state,0x104)==1 && lk_xnu_swap_get(state,0x54)==42);
    // Updating an overlay must preserve the base and its crop rectangle.
    memset(update,0,sizeof(update));
    lk_xnu_swap_put(update,0x50,2);lk_xnu_swap_put(update,0x104,2);
    lk_xnu_swap_put(update,0x58,43);lk_xnu_swap_merge(state,update);
    assert(lk_xnu_swap_get(state,0x104)==3 && lk_xnu_swap_get(state,0x54)==42);
    assert(lk_xnu_swap_get(state,0x64)==123);
    // Begin/End without SetLayer is a fence-only transaction, not a black frame.
    memset(update,0,sizeof(update));lk_xnu_swap_put(update,0x50,3);
    lk_xnu_swap_merge(state,update);
    assert(lk_xnu_swap_get(state,0x104)==3 && lk_xnu_swap_get(state,0x50)==3);
    // A disable beats a stale nonzero id in that transaction, but not other planes.
    lk_xnu_swap_put(update,0x104,0x80000002U);lk_xnu_swap_put(update,0x108,2);
    lk_xnu_swap_put(update,0x58,99);lk_xnu_swap_merge(state,update);
    assert(lk_xnu_swap_get(state,0x104)==1 && !lk_xnu_swap_get(state,0x58));
    memset(update,0,sizeof(update));lk_xnu_swap_put(update,0x104,1);
    lk_xnu_swap_merge(state,update);assert(!lk_xnu_swap_get(state,0x104));
    puts("Framebuffer transactions: preserve untouched planes, empty fences, explicit disable and id0 removal passed");
}
