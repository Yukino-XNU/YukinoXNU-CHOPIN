#include <lk/goodix.h>
#include <lk/spi.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
static void p16(unsigned char *p,unsigned n){p[0]=n;p[1]=n>>8;}
static void p32(unsigned char *p,unsigned n){p16(p,n);p16(p+2,n>>16);}
static void seal(unsigned char *p,unsigned n){unsigned sum=0;for(unsigned i=0;i<n-2;++i)sum+=p[i];p16(p+n-2,sum);}
static unsigned char info[192],version[28],event[90];
static unsigned prefix=8,ack,fail;
static int transfer(void *unused,const unsigned char *tx,unsigned char *rx,lk_u32 n)
{
    (void)unused;memset(rx,0,n);if(fail)return -3;
    unsigned addr=(unsigned)tx[1]<<24|(unsigned)tx[2]<<16|(unsigned)tx[3]<<8|tx[4];
    if(tx[0]==0xf0){assert(addr==0x10400 && n==6 && !tx[5]);++ack;return 0;}
    assert(tx[0]==0xf1);
    if(prefix==8 && n>=8){
        if(addr==0x10014)memcpy(rx+8,version,n-8);
        else if(addr==0x10070)memcpy(rx+8,info,n-8);
        else if(addr>=0x10400 && addr+n-8<=0x10400+90)memcpy(rx+8,event+addr-0x10400,n-8);
    }
    return 0;
}
struct fifo {unsigned words[8],read_at,write_at,expected,starts,cs,resets,hang;unsigned long long now;};
static lk_u32 rd(void *ctx,lk_u32 reg)
{
    struct fifo *m=ctx;
    if(reg==0x20)return m->hang ? 0:1;
    if(reg==0x1c)return 1;
    assert(reg==0x14 && m->read_at<m->write_at);return m->words[m->read_at++]^0x5a5a5a5a;
}
static void wr(void *ctx,lk_u32 reg,lk_u32 value)
{
    struct fifo *m=ctx;
    if(reg==0x10){assert(m->write_at<8);m->words[m->write_at++]=value;}
    if(reg==4){m->expected=((value>>16)&65535)+1;m->read_at=m->write_at=0;}
    if(reg==0x18){
        if(value&4)++m->resets;
        if(value&1){assert((value&((1U<<18)|(1U<<19)|128))==((1U<<18)|(1U<<19)|128));assert(m->write_at==(m->expected+3)/4);++m->starts;}
        m->cs=(value&128)!=0;
    }
}
static lk_u64 clock_us(void *ctx){return ++((struct fifo *)ctx)->now;}
int main(void)
{
    /* Stock corot's maximum packed frequency tables, not an empty fixture. */
    p16(info,sizeof(info));unsigned at=32;
    const unsigned counts[5]={5,10,10,10,8};
    /* Enough space for all tables and the validated misc prefix. */
    unsigned char full_info[256]={0};unsigned end=32;
    for(unsigned i=0;i<5;++i){full_info[end++]=counts[i];for(unsigned j=0;j<counts[i];++j){p16(full_info+end,100+j);end+=2;}}
    p16(full_info,sizeof(full_info));p32(full_info+end,0x10100);p32(full_info+end+44,0x10400);
    p16(full_info+end+48,8);p16(full_info+end+50,8);seal(full_info,sizeof(full_info));
    struct lk_goodix checked={0};assert(!lk_goodix_info(&checked,full_info,sizeof(full_info)));
    full_info[32]=6;seal(full_info,sizeof(full_info));assert(lk_goodix_info(&checked,full_info,sizeof(full_info))<0);
    for(unsigned i=0;i<5;++i){info[at++]=1;p16(info+at,100+i);at+=2;}
    p32(info+at,0x10100);p32(info+at+44,0x10400);p16(info+at+48,8);p16(info+at+50,8);seal(info,sizeof(info));
    memcpy(version+10,"9916R",5);seal(version,sizeof(version));
    struct lk_goodix g={.transfer=transfer,.max_x=12200,.max_y=27120};
    assert(!lk_goodix_open(&g) && g.prefix==8 && g.event_addr==0x10400 && !strcmp(g.product,"9916R"));
    struct lk_touch_frame out;memset(&out,0xa5,sizeof(out));
    event[0]=0x80;event[2]=2;event[8]=0x10;p16(event+10,1000);p16(event+12,2000);
    event[16]=0x70;p16(event+18,12000);p16(event+20,27000);seal(event,8);seal(event+8,18);
    assert(lk_goodix_poll(&g,&out)==1 && out.mask==0x82 && out.x[1]==1000 && out.y[7]==27000 && ack==1);
    /* Stock parser takes the high nibble for ID; low finger flags may be
     * nonzero. Old code rejected these otherwise valid physical frames. */
    for(unsigned flag=0;flag<16;++flag){
        if((flag&13)==1)continue;
        event[8]=0x10|flag;seal(event+8,18);
        assert(lk_goodix_poll(&g,&out)==1 && out.mask==0x82 && out.x[1]==1000);
    }
    /* Pen/hover is not a finger; validate its full payload and release. */
    event[8]=0x13;seal(event+8,18);assert(lk_goodix_poll(&g,&out)==1 && !out.mask);
    event[8]=0x10;seal(event+8,18);assert(lk_goodix_poll(&g,&out)==1 && out.mask==0x82);
    struct lk_touch_frame saved=out;
    event[8]=0xa0;seal(event+8,18);assert(lk_goodix_poll(&g,&out)<0 && !memcmp(&saved,&out,sizeof(out)));
    event[8]=0x10;p16(event+10,12201);seal(event+8,18);assert(lk_goodix_poll(&g,&out)<0);
    p16(event+10,1000);event[2]=11;seal(event,8);assert(lk_goodix_poll(&g,&out)<0);
    event[2]=2;seal(event,8);
    event[16]=0x10;seal(event+8,18);assert(lk_goodix_poll(&g,&out)<0 && !memcmp(&saved,&out,sizeof(out)));
    event[2]=0;seal(event,8);assert(lk_goodix_poll(&g,&out)==1 && !out.mask);
    event[0]=0x40;event[2]=1;seal(event,8);
    assert(lk_goodix_poll(&g,&out)==-4 && g.request==1 && !out.mask);
    unsigned ack_before=ack;event[6]^=1;
    assert(lk_goodix_poll(&g,&out)<0 && ack==ack_before && g.header[0]==0x40);
    event[0]=0;assert(!lk_goodix_poll(&g,&out));
    memset(event,0,sizeof(event));event[0]=0x88;event[2]=10;
    for(unsigned i=0;i<10;++i){event[8+i*8]=(i<<4)|8;p16(event+10+i*8,1200+i);p16(event+12+i*8,2700+i);}
    seal(event,8);seal(event+8,82);
    assert(lk_goodix_poll(&g,&out)==1 && out.mask==0x3ff && out.x[9]==1209 && out.y[9]==2709);
    saved=out;event[89]^=1;
    assert(lk_goodix_poll(&g,&out)<0 && !memcmp(&saved,&out,sizeof(out)));
    event[2]=0;seal(event,8);assert(lk_goodix_poll(&g,&out)==1 && !out.mask);
    info[32]=255;seal(info,sizeof(info));assert(lk_goodix_info(&g,info,sizeof(info))<0);
    fail=1;assert(lk_goodix_poll(&g,&out)==-3);fail=0;
    struct fifo model={0};struct lk_spi bus={.context=&model,.read=rd,.write=wr,.time_us=clock_us,
        .source_hz=26000000,.speed_hz=6000000,.timeout_us=100,.pad=1};
    unsigned char tx[1032],rx[1032];for(unsigned i=0;i<sizeof(tx);++i)tx[i]=i*13;
    assert(!lk_mtk_spi_init(&bus));
    assert(!lk_mtk_spi_transfer(&bus,tx,rx,sizeof(tx)) && model.starts==33 && !model.cs);
    for(unsigned i=0;i<sizeof(tx);++i)assert(rx[i]==(unsigned char)(tx[i]^0x5a));
    model.hang=1;assert(lk_mtk_spi_transfer(&bus,tx,rx,9)==-3 && bus.failed && !model.cs);
    unsigned commands=model.starts;assert(lk_mtk_spi_transfer(&bus,tx,rx,9)<0 && model.starts==commands);
    puts("Touch: stock finger flags/pen exclusion, ten-contact continuation/release, bad checksums/IDs/lengths, firmware requests, SPI multi-FIFO CS and timeout ownership passed");
}
