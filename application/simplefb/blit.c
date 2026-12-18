#include <lk/fb_blit.h>
#include <lk/memory.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

static int valid(const struct lk_framebuffer *f)
{
    return f && f->base && f->size && f->size<=~(lk_u64)0-f->base &&
        f->width && f->height && f->width<=16384 && f->height<=16384 &&
        f->stride>=f->width*4 && (lk_u64)f->stride*f->height<=f->size &&
        f->format>=LK_PIXEL_XRGB8888 && f->format<=LK_PIXEL_ABGR8888;
}
int lk_fb_blit(const struct lk_framebuffer *d,const struct lk_framebuffer *s,
               int sx,int sy,int dx,int dy,int width,int height,int blend)
{
    if(!valid(d) || !valid(s))return -1;
    if(d->base<s->base+s->size && s->base<d->base+d->size)return -1;
    long long x=sx,y=sy,u=dx,v=dy,w=width,h=height;
    if(w<=0 || h<=0)return 0;
    if(x<0){u-=x;w+=x;x=0;}if(y<0){v-=y;h+=y;y=0;}
    if(u<0){x-=u;w+=u;u=0;}if(v<0){y-=v;h+=v;v=0;}
    if(w>(long long)s->width-x)w=(long long)s->width-x;
    if(h>(long long)s->height-y)h=(long long)s->height-y;
    if(w>(long long)d->width-u)w=(long long)d->width-u;
    if(h>(long long)d->height-v)h=(long long)d->height-v;
    if(w<=0 || h<=0)return 0;
    int reverse=(s->format==LK_PIXEL_XBGR8888 || s->format==LK_PIXEL_ABGR8888) !=
                (d->format==LK_PIXEL_XBGR8888 || d->format==LK_PIXEL_ABGR8888);
    int alpha=blend && (s->format==LK_PIXEL_ARGB8888 || s->format==LK_PIXEL_ABGR8888);
    for(long long row=0;row<h;++row){
        const unsigned char *in=(const void *)(lk_uptr)(s->base+(lk_u64)(y+row)*s->stride+(lk_u64)x*4);
        unsigned char *out=(void *)(lk_uptr)(d->base+(lk_u64)(v+row)*d->stride+(lk_u64)u*4);
        if(!reverse && !alpha){memcpy(out,in,(lk_u64)w*4);continue;}
        for(long long col=0;col<w;++col,in+=4,out+=4){
            unsigned a=alpha ? in[3]:255;
            if(a==255){
                /* Opaque pixels never depend on the old destination. Keep
                 * unaligned buffers valid and preserve channel/alpha rules. */
                lk_u32 pixel;__builtin_memcpy(&pixel,in,4);
                if(reverse)pixel=(pixel&0x0000ff00U)|((pixel&255U)<<16)|((pixel>>16)&255U);
                pixel|=0xff000000U;__builtin_memcpy(out,&pixel,4);
            }else{
                for(unsigned c=0;c<3;++c){
                    unsigned value=in[reverse ? 2-c:c]+((unsigned)out[c]*(255-a)+127)/255;
                    out[c]=(unsigned char)(value>255 ? 255:value);
                }
                out[3]=255;
            }
        }
    }
    return 1;
}

static inline unsigned xr10_ch(unsigned c)
{
    int v = (int)c - 383;
    if (v < 0) v = 0;
    v >>= 1;
    return (unsigned)(v > 255 ? 255 : v);
}

int lk_fb_blit_scaled(const struct lk_framebuffer *d,const struct lk_framebuffer *s,
                     int sx,int sy,int sw,int sh,int dx,int dy,int dw,int dh,int blend)
{
    int xr10 = (blend < 0);
    if(!xr10 && sw==dw && sh==dh)return lk_fb_blit(d,s,sx,sy,dx,dy,dw,dh,blend);
    if(!valid(d) || !valid(s))return -1;
    if(d->base<s->base+s->size && s->base<d->base+d->size)return -1;
    if(sw<=0 || sh<=0 || dw<=0 || dh<=0)return 0;
    long long left=dx<0 ? 0:dx,top=dy<0 ? 0:dy;
    long long right=(long long)dx+dw,bottom=(long long)dy+dh;
    if(right>d->width)right=d->width;
    if(bottom>d->height)bottom=d->height;
    int reverse=(s->format==LK_PIXEL_XBGR8888 || s->format==LK_PIXEL_ABGR8888) !=
                (d->format==LK_PIXEL_XBGR8888 || d->format==LK_PIXEL_ABGR8888);
    int alpha=(blend > 0) && (s->format==LK_PIXEL_ARGB8888 || s->format==LK_PIXEL_ABGR8888),changed=0;
    long long start=(left-dx)*sw,first=(long long)sx+start/dw,remainder=start%dw;
    long long step=sw/dw,fraction=sw%dw;
    for(long long y=top;y<bottom;++y){
        long long iy=(long long)sy+(y-dy)*sh/dh;
        if(iy<0 || iy>=s->height)continue;
        const unsigned char *row=(const void *)(lk_uptr)(s->base+(lk_u64)iy*s->stride);
        unsigned char *out=(void *)(lk_uptr)(d->base+(lk_u64)y*d->stride+(lk_u64)left*4);
        long long ix=first,error=remainder;
        for(long long x=left;x<right;++x,out+=4){
            if(ix>=0 && ix<s->width){
                const unsigned char *in=row+ix*4;
                unsigned a=alpha ? in[3]:255;
                if(xr10){
                    lk_u32 w;__builtin_memcpy(&w,in,4);
                    lk_u32 pixel=0xff000000U|(xr10_ch((w>>20)&0x3ffU)<<16)|
                                 (xr10_ch((w>>10)&0x3ffU)<<8)|xr10_ch(w&0x3ffU);
                    __builtin_memcpy(out,&pixel,4);
                }else if(a==255){
                    lk_u32 pixel;__builtin_memcpy(&pixel,in,4);
                    if(reverse)pixel=(pixel&0x0000ff00U)|((pixel&255U)<<16)|((pixel>>16)&255U);
                    pixel|=0xff000000U;__builtin_memcpy(out,&pixel,4);
                }else{
                    for(unsigned c=0;c<3;++c){
                        unsigned value=in[reverse ? 2-c:c]+((unsigned)out[c]*(255-a)+127)/255;
                        out[c]=(unsigned char)(value>255 ? 255:value);
                    }
                    out[3]=255;
                }
                changed=1;
            }
            ix+=step;error+=fraction;
            if(error>=dw){++ix;error-=dw;}
        }
    }
    return changed;
}


int lk_fb_blit_xr10_scaled(const struct lk_framebuffer *d,const struct lk_framebuffer *s,
                           int sx,int sy,int sw,int sh,int dx,int dy,int dw,int dh)
{
    return lk_fb_blit_scaled(d,s,sx,sy,sw,sh,dx,dy,dw,dh,-1);
}

#if defined(__clang__)
#pragma clang attribute pop
#endif
