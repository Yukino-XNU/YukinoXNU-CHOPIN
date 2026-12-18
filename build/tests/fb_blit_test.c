#include <lk/fb_blit.h>
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

/* Independent scalar oracle: all alpha values, both channel orders, X/ARGB
 * and unaligned/padded buffers. Opaque fast paths must remain pixel-exact. */
static void all_alpha(void)
{
    unsigned char input[1+2*12],output[1+3*16+1];
    for(unsigned sf=LK_PIXEL_XRGB8888;sf<=LK_PIXEL_ABGR8888;++sf)
    for(unsigned df=LK_PIXEL_XRGB8888;df<=LK_PIXEL_XBGR8888;++df)
    for(unsigned blend=0;blend<2;++blend)
    for(unsigned alpha=0;alpha<256;++alpha){
        memset(input,0xcd,sizeof(input));memset(output,97,sizeof(output));
        for(unsigned y=0;y<2;++y)for(unsigned x=0;x<2;++x){
            unsigned char *p=input+1+y*12+x*4;
            p[0]=(unsigned char)(19+x*31);p[1]=(unsigned char)(37+y*47);p[2]=211;p[3]=(unsigned char)alpha;
        }
        struct lk_framebuffer src={(lk_uptr)(input+1),24,2,2,12,(enum lk_pixel_format)sf};
        struct lk_framebuffer dst={(lk_uptr)(output+1),48,3,3,16,(enum lk_pixel_format)df};
        assert(lk_fb_blit_scaled(&dst,&src,0,0,2,2,0,0,3,3,(int)blend)==1);
        int reverse=(sf==LK_PIXEL_XBGR8888 || sf==LK_PIXEL_ABGR8888)!=(df==LK_PIXEL_XBGR8888);
        unsigned a=blend && (sf==LK_PIXEL_ARGB8888 || sf==LK_PIXEL_ABGR8888) ? alpha:255;
        for(unsigned y=0;y<3;++y)for(unsigned x=0;x<3;++x){
            const unsigned char *in=input+1+(y*2/3)*12+(x*2/3)*4;
            const unsigned char *out=output+1+y*16+x*4;
            for(unsigned c=0;c<3;++c){
                unsigned v=in[reverse ? 2-c:c]+(97*(255-a)+127)/255;
                assert(out[c]==(v>255 ? 255:v));
            }
            assert(out[3]==255);
        }
        for(unsigned y=0;y<3;++y)for(unsigned x=12;x<16;++x)assert(output[1+y*16+x]==97);
        assert(output[0]==97 && output[sizeof(output)-1]==97);
    }
}

int main(void)
{
    all_alpha();
    unsigned char source[4*4*4],guarded[16+6*4*4+16];
    memset(guarded,0xee,sizeof(guarded));memset(source,0,sizeof(source));
    for(unsigned i=0;i<16;++i){source[i*4]=(unsigned char)(i+1);source[i*4+3]=255;}
    struct lk_framebuffer src={(lk_uptr)source,sizeof(source),4,4,16,LK_PIXEL_ARGB8888};
    struct lk_framebuffer dst={(lk_uptr)(guarded+16),6*4*4,4,4,24,LK_PIXEL_XRGB8888};
    assert(lk_fb_blit(&dst,&src,0,0,-1,-1,4,4,0)==1);
    assert(guarded[16]==6 && guarded[16+2*24+2*4]==16);
    for(unsigned row=0;row<4;++row)
        for(unsigned col=16;col<24;++col)assert(guarded[16+row*24+col]==0xee);
    for(unsigned i=0;i<16;++i)assert(guarded[i]==0xee && guarded[sizeof(guarded)-16+i]==0xee);
    unsigned char before[sizeof(guarded)];memcpy(before,guarded,sizeof(guarded));
    assert(lk_fb_blit(&dst,&src,INT_MIN,INT_MIN,INT_MAX,INT_MAX,INT_MAX,INT_MAX,0)==0);
    assert(!memcmp(before,guarded,sizeof(guarded)));
    struct lk_framebuffer bad=src;bad.stride=3;
    assert(lk_fb_blit(&dst,&bad,0,0,0,0,4,4,0)==-1);
    assert(!memcmp(before,guarded,sizeof(guarded)));
    assert(lk_fb_blit(&src,&src,0,0,0,0,4,4,0)==-1);
    unsigned char *pixel=guarded+16;pixel[0]=100;pixel[1]=80;pixel[2]=60;
    source[0]=10;source[1]=20;source[2]=30;source[3]=128;
    assert(lk_fb_blit(&dst,&src,0,0,0,0,1,1,1)==1);
    assert(pixel[0]==60 && pixel[1]==60 && pixel[2]==60 && pixel[3]==255);
    src.format=LK_PIXEL_ABGR8888;source[0]=1;source[1]=2;source[2]=3;
    assert(lk_fb_blit(&dst,&src,0,0,0,0,1,1,0)==1);
    assert(pixel[0]==3 && pixel[1]==2 && pixel[2]==1);
    src.format=LK_PIXEL_ARGB8888;
    for(unsigned i=0;i<16;++i){source[i*4]=(unsigned char)(i+1);source[i*4+3]=255;}
    memset(guarded+16,0,6*4*4);
    assert(lk_fb_blit_scaled(&dst,&src,0,0,4,4,0,0,2,2,0)==1);
    assert(guarded[16]==1 && guarded[20]==3 && guarded[40]==9 && guarded[44]==11);
    assert(lk_fb_blit_scaled(&dst,&src,1,1,2,2,0,0,4,4,0)==1);
    assert(guarded[16]==6 && guarded[20]==6 && guarded[24]==7 && guarded[16+3*24+3*4]==11);
    // Cropping a scaled negative destination must keep the original origin.
    assert(lk_fb_blit_scaled(&dst,&src,0,0,4,4,-1,-1,2,2,0)==1);
    assert(guarded[16]==11);
    memcpy(before,guarded,sizeof(before));
    assert(lk_fb_blit_scaled(&dst,&src,INT_MIN,INT_MIN,INT_MAX,INT_MAX,INT_MAX,INT_MAX,1,1,0)==0);
    assert(!memcmp(before,guarded,sizeof(before)));
    assert(lk_fb_blit_scaled(&dst,&bad,0,0,4,4,0,0,2,2,0)==-1);
    assert(lk_fb_blit_scaled(&src,&src,0,0,4,4,0,0,2,2,0)==-1);
    // Padding and both allocation guards survive scaled copies as well.
    for(unsigned row=0;row<4;++row)
        for(unsigned col=16;col<24;++col)assert(guarded[16+row*24+col]==0);
    for(unsigned i=0;i<16;++i)assert(guarded[i]==0xee && guarded[sizeof(guarded)-16+i]==0xee);
    puts("Framebuffer: clipped/padded copies, extreme rectangles, overlap refusal, premultiplied alpha and channel conversion passed");
}
