/* SPDX-License-Identifier: MIT */
#pragma once
#include <lk/types.h>

struct lk_xnu_viewport {
    int x, y;
    lk_u32 width, height;
};

static inline int lk_xnu_viewport_fill(lk_u32 pw, lk_u32 ph, lk_u32 cw,
                                      lk_u32 ch, struct lk_xnu_viewport *v)
{
    if(!v || !pw || !ph || !cw || !ch || pw>16384 || ph>16384 || cw>16384 || ch>16384)return -1;
    if((lk_u64)pw*ch >= (lk_u64)ph*cw){
        v->width=pw;v->height=(lk_u32)(((lk_u64)ch*pw+cw-1)/cw);
    }else{
        v->height=ph;v->width=(lk_u32)(((lk_u64)cw*ph+ch-1)/ch);
    }
    v->x=-(int)(v->width-pw)/2;v->y=-(int)(v->height-ph)/2;
    return 0;
}

static inline int lk_xnu_viewport_panel(lk_u32 pw, lk_u32 ph, lk_u32 cw,
                                       lk_u32 ch, struct lk_xnu_viewport *v)
{
    if(lk_xnu_viewport_fill(pw,ph,cw,ch,v))return -1;
    v->x=0;v->y=0;v->width=pw;v->height=ph;
    return 0;
}

static inline lk_u32 lk_xnu_viewport_axis(lk_u32 raw, lk_u32 maximum,
                                         lk_u32 panel, int origin, lk_u32 extent)
{
    if(!maximum || !panel || panel>16384 || !extent)return 0;
    if(raw>=maximum)raw=maximum-1;
    long long p=(long long)((lk_u64)raw*panel*65536/maximum)-(long long)origin*65536;
    if(p<=0)return 0;
    lk_u64 value=(lk_u64)p/extent;
    return value>65535 ? 65535:(lk_u32)value;
}

static inline lk_u32 lk_xnu_viewport_pixel(lk_u32 normalized, lk_u32 panel,
                                          int origin, lk_u32 extent)
{
    if(!panel || !extent)return 0;
    long long p=(long long)origin+(long long)((lk_u64)normalized*extent>>16);
    return p<0 ? 0:p>=panel ? panel-1:(lk_u32)p;
}
