#pragma once
#include <lk/types.h>

#define LK_XNU_SWAP_BYTES 0x46c
#define LK_XNU_SWAP_LAYERS 4
static inline lk_u32 lk_xnu_swap_get(const unsigned char *p,unsigned offset)
{lk_u32 value;__builtin_memcpy(&value,p+offset,4);return value;}
static inline void lk_xnu_swap_put(unsigned char *p,unsigned offset,lk_u32 value)
{__builtin_memcpy(p+offset,&value,4);}

/* iOS 16 kern_SwapSetLayer: +0x104 marks touched layers; +0x108 marks
 * explicitly disabled ones. Unmentioned layers keep their previous surface
 * and rectangles. Internally state+0x104 is normalized to the active mask. */
static inline void lk_xnu_swap_merge(unsigned char *state,const unsigned char *update)
{
    lk_u32 touched=lk_xnu_swap_get(update,0x104)&15;
    lk_u32 disabled=lk_xnu_swap_get(update,0x108)&touched;
    lk_u32 active=lk_xnu_swap_get(state,0x104);
    for(unsigned i=0;i<LK_XNU_SWAP_LAYERS;++i){
        lk_u32 bit=1U<<i;
        if(!(touched&bit))continue;
        lk_u32 id=lk_xnu_swap_get(update,0x54+4*i);
        if(disabled&bit)id=0;
        lk_xnu_swap_put(state,0x54+4*i,id);
        __builtin_memcpy(state+0x64+16*i,update+0x64+16*i,16);
        __builtin_memcpy(state+0xc4+16*i,update+0xc4+16*i,16);
        __builtin_memcpy(state+0x114+4*i,update+0x114+4*i,4);
        active=id ? active|bit:active&~bit;
    }
    lk_xnu_swap_put(state,0x50,lk_xnu_swap_get(update,0x50));
    lk_xnu_swap_put(state,0x104,active&15);
    lk_xnu_swap_put(state,0x108,0);
}
