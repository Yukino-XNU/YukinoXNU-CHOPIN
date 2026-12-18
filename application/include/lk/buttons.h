#pragma once
#include <lk/types.h>

/* Bit order is the native HID bridge: power, volume-up, volume-down. */
#define LK_BUTTON_MASK 7U
struct lk_buttons {
    lk_u64 changed[3];
    unsigned candidate, stable, armed;
};

/* Each key debounces independently. Ignore keys held across boot until a
 * stable release. An invalid bus sample releases events once and re-arms
 * only after a real release; it must never manufacture a press. */
static inline unsigned lk_buttons_update(struct lk_buttons *b, unsigned sample,
                                         lk_u64 now, lk_u64 debounce)
{
    unsigned previous=b->stable;
    if(sample&~LK_BUTTON_MASK){
        b->candidate=b->stable=b->armed=0;
        for(unsigned i=0;i<3;++i)b->changed[i]=now;
        return previous;
    }
    for(unsigned i=0;i<3;++i){
        unsigned bit=1U<<i;
        if((sample^b->candidate)&bit){b->candidate^=bit;b->changed[i]=now;}
        if(now-b->changed[i]<debounce)continue;
        if(!(sample&bit)){b->stable&=~bit;b->armed|=bit;}
        else if(b->armed&bit)b->stable|=bit;
    }
    return previous^b->stable;
}
