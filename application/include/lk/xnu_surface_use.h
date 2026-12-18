#pragma once
#include <lk/types.h>

/* iOS 16 IOSurfaceClientIsInUse reads two u32 category counters at state+0x18.
 * Each client contributes once per category (its library counts locally).
 * A display snapshot also contributes until its CPU read has finished. */
static inline int lk_surface_use_adjust(lk_u32 *counts, unsigned category, int delta)
{
    if(category>1 || (delta!=1 && delta!=-1))return -1;
    lk_u32 *word=counts+category,old=__atomic_load_n(word,__ATOMIC_RELAXED);
    do {
        if((delta<0 && !old) || (delta>0 && old==~(lk_u32)0))return -1;
    } while(!__atomic_compare_exchange_n(word,&old,old+delta,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED));
    return 0;
}
