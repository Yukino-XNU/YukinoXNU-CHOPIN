#include <lk/wifi_runtime.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
static lk_u32 le(const unsigned char *p){return p[0]|(lk_u32)p[1]<<8|(lk_u32)p[2]<<16|(lk_u32)p[3]<<24;}
static void put(unsigned char *p,lk_u32 n){for(unsigned i=0;i<4;++i)p[i]=n>>(8*i);}
static void be(unsigned char *p,lk_u32 n){for(unsigned i=0;i<4;++i)p[3-i]=n>>(8*i);}
struct rom {unsigned writes,reads,own_reads,crypto,own;int stuck,dead,removed;lk_u64 now;};
static int rd(void *ctx,lk_u32 address,lk_u32 *value)
{
    struct rom *r=ctx;if(r->removed)return -2;
    switch(address){
    case 0x81021604:*value=r->dead ? 0xdead0001:((r->crypto && ++r->reads>3 && !r->stuck) ? 0x1d1e:0);break;
    case 0x7c060010:*value=(r->own && ++r->own_reads>2) ? 0:4;break;
    case 0x7c0600f0:*value=0x10;break;
    default:assert(0);
    }return 0;
}
static int wr(void *ctx,lk_u32 a,lk_u32 v)
{
    struct rom *r=ctx;++r->writes;
    if(a==0x70026554)assert(v==0x74037001);
    else if(a==0x70026558)assert(v==0x70007000);
    else if(a==0x70025034){assert(v==1);r->crypto=1;}
    else if(a==0x7c060010){assert(v==2);r->own=1;}
    else assert(0);return 0;
}
static lk_u64 now(void *ctx){return ((struct rom *)ctx)->now;}
static void delay(void *ctx,unsigned us){((struct rom *)ctx)->now+=us;}
static void rom_test(void)
{
    struct rom r={0};struct lk_wifi_register_io io={&r,rd,wr,now,delay};struct lk_wifi_rom s;
    assert(!lk_wifi_mt6639_rom_start(&io,&s) && s.stage==5 && s.index==0x1d1e && !s.own && s.sync==0x10);
    assert(r.writes==4 && r.now==5000);
    memset(&r,0,sizeof(r));r.dead=1;assert(lk_wifi_mt6639_rom_start(&io,&s)==-6 && s.stage==2 && r.writes==2);
    memset(&r,0,sizeof(r));r.stuck=1;assert(lk_wifi_mt6639_rom_start(&io,&s)==-3 && s.stage==3 && r.now<=1000000 && !r.own);
    memset(&r,0,sizeof(r));r.removed=1;assert(lk_wifi_mt6639_rom_start(&io,&s)==-2 && s.stage==2);
}
struct transport {
    struct lk_wifi_bundle bundle;struct lk_wifi_image ram,patch;
    unsigned calls,seq,region,at,received,total,ready,patch_skipped,sema_retries,start_flags;
    int skip,busy,bad_seq,bad_type,fail,device_error;lk_u64 delayed;
};
static int exchange(void *ctx,const void *packet,unsigned size,void *event,unsigned cap,unsigned *event_size)
{
    struct transport *t=ctx;const unsigned char *p=packet;unsigned cid=event ? p[36]:0,seq=event ? p[39]:t->seq;++t->calls;
    if(event){
        assert(size>=64 && size<=LK_WIFI_COMMAND_SIZE && (le(p)&0xffff)==size);
        assert(((le(p)>>23)&3)==2 && le(p+4)==(1U<<14));
        assert((p[32]|(unsigned)p[33]<<8)==size-32 && p[37]==0xa0 && !p[34] && !p[35]);
        assert(seq==((t->seq+1)&255));t->seq=seq;
    }else assert(size>0 && size<=LK_WIFI_SCATTER_SIZE);
    if(t->fail)return -11;
    unsigned eid=1,status=t->device_error ? 3:0;
    if(cid==0x10){assert(size==68 && le(p+64)==1);eid=4;
        if(t->busy || t->sema_retries++<2)status=0;else status=t->skip ? 1:2;
        if(status==1){t->patch_skipped=1;t->region=0;}
    }else if(cid==1 || cid==5){
        const struct lk_wifi_image *image=cid==5 ? &t->patch:&t->ram;
        assert(t->region<image->count && !t->received && size==76);
        const struct lk_wifi_region *r=&image->regions[t->region];
        assert(le(p+64)==r->address && le(p+68)==r->size && (le(p+72)&0x80000000));
        if((cid==5 && r->security==0x01000000) || (cid==1 && (r->features&1)))assert((le(p+72)&9)==9);
        t->total=r->size;t->at=r->offset;
    }else if(!cid){
        assert(!event && !cap && t->received<t->total);
        const struct lk_wifi_file *f=(t->patch_skipped ? &t->bundle.files[0]:&t->bundle.files[1]);
        unsigned n=t->total-t->received;if(n>LK_WIFI_SCATTER_SIZE)n=LK_WIFI_SCATTER_SIZE;
        assert(size==n && !memcmp(p,(const unsigned char *)f->data+t->at+t->received,n));
        t->received+=n;
        if(t->received==t->total){t->received=0;++t->region;}
    }else if(cid==7){assert(t->region==t->patch.count && size==68 && !le(p+64));t->patch_skipped=1;t->region=0;
    }else if(cid==4){assert(t->region==t->ram.count && size==64);eid=3;
    }else if(cid==2){assert(size==72 && le(p+64)==(1|t->start_flags) && le(p+68)==t->ram.regions[0].address);
    }else assert(0);
    *event_size=0;
    if(event){assert(cap>=12);unsigned char *out=event;memset(out,0,12);out[0]=12;out[3]=t->bad_type ? 0:0xe0;
        out[4]=eid;out[5]=t->bad_seq ? seq+1:seq;out[8]=status;*event_size=12;}
    return 0;
}
static int ready(void *ctx){++((struct transport *)ctx)->ready;return 0;}
static void pause_us(void *ctx,unsigned n){((struct transport *)ctx)->delayed+=n;}
static void init(struct transport *t,const struct lk_wifi_bundle *b)
{
    memset(t,0,sizeof(*t));t->bundle=*b;
    assert(!lk_wifi_connac_image(b->files[0].data,b->files[0].size,&t->ram));
    assert(!lk_wifi_connac_patch(b->files[1].data,b->files[1].size,&t->patch));
}
static void downloads(const struct lk_wifi_bundle *b)
{
    struct transport t;struct lk_wifi_download s;unsigned char workspace[LK_WIFI_COMMAND_SIZE];
    struct lk_wifi_download_io io={&t,exchange,ready,pause_us,0};init(&t,b);
    assert(!lk_wifi_download(&io,b,workspace,sizeof(workspace),&s) && s.stage==9 && t.ready==1);
    unsigned total=0;for(unsigned i=0;i<t.ram.count;++i)total+=t.ram.regions[i].size;
    for(unsigned i=0;i<t.patch.count;++i)total+=t.patch.regions[i].size;
    assert(s.bytes==total && s.commands==t.calls && t.delayed==200000);
    init(&t,b);t.start_flags=LK_WIFI_START_DELAY_CALIBRATION;io.start_flags=t.start_flags;
    assert(!lk_wifi_download(&io,b,workspace,sizeof(workspace),&s) && s.stage==9 && t.ready==1);
    init(&t,b);io.start_flags=4;assert(lk_wifi_download(&io,b,workspace,sizeof(workspace),&s)==-1 && !t.calls);
    io.start_flags=0;
    init(&t,b);t.skip=1;assert(!lk_wifi_download(&io,b,workspace,sizeof(workspace),&s) && s.patch_skipped);
    init(&t,b);t.busy=1;assert(lk_wifi_download(&io,b,workspace,sizeof(workspace),&s)==-3 && t.calls==50 && !t.ready);
    init(&t,b);t.bad_seq=1;assert(lk_wifi_download(&io,b,workspace,sizeof(workspace),&s)==-4 && t.calls==1);
    init(&t,b);t.bad_type=1;assert(lk_wifi_download(&io,b,workspace,sizeof(workspace),&s)==-4 && t.calls==1);
    init(&t,b);t.fail=1;assert(lk_wifi_download(&io,b,workspace,sizeof(workspace),&s)==-11 && t.calls==1);
    init(&t,b);t.device_error=1;assert(lk_wifi_download(&io,b,workspace,sizeof(workspace),&s)==-7 && !t.ready);
    printf("Firmware command/scatter contract passed: %u bytes; real DMA is not emulated\n",total);
}
int main(int argc,char **argv)
{
    rom_test();
    unsigned char compact[12]={9,0,0,0xe0,4,17,0,0,2};unsigned status=99;
    assert(!lk_wifi_init_result(compact,9,4,17,&status) && status==2);
    status=99;assert(lk_wifi_init_result(compact,8,4,17,&status) && status==99);
    compact[0]=12;assert(lk_wifi_init_result(compact,9,4,17,&status) && status==99);
    assert(!lk_wifi_init_result(compact,12,4,17,&status) && status==2);
    /* Literal RXD-stripped reply from the physical MT6639, not the generic
     * header comment. Both validation layers must accept the same wire type. */
    unsigned char captured[12]={0x0c,0,7,0,4,1,0,0,2,0,0,0};
    assert(!lk_wifi_init_result(captured,sizeof(captured),4,1,&status) && status==2);
    for(unsigned type=0;type<=0xffff;++type){captured[2]=type;captured[3]=type>>8;status=99;
        int e=lk_wifi_init_result(captured,sizeof(captured),4,1,&status);
        if(type==7 || type==0xe000)assert(!e && status==2);
        else assert(e==-4 && status==99);
    }
    captured[2]=7;captured[3]=0;status=99;
    assert(lk_wifi_init_result(captured,sizeof(captured),3,1,&status)==-4 && status==99);
    assert(lk_wifi_init_result(captured,sizeof(captured),4,2,&status)==-4 && status==99);
    unsigned char ram[80]={0},patch[164]={0};
    ram[0]=0xaa;put(ram+4+16,0x91c000);put(ram+4+20,4);ram[4+24]=0x21;
    ram[sizeof(ram)-36+2]=1;ram[sizeof(ram)-36+3]=2;
    put(patch+24,~0U);be(patch+44,1);be(patch+96,2);be(patch+100,160);be(patch+104,4);
    be(patch+108,0x900000);be(patch+112,4);be(patch+116,0x01000000);
    struct lk_wifi_bundle b={.files={{ram,sizeof(ram)},{patch,sizeof(patch)}}};downloads(&b);
    /* Reject unsupported compression before sending even a semaphore command. */
    ram[28]|=8;struct transport t;init(&t,&b);struct lk_wifi_download s;unsigned char w[LK_WIFI_COMMAND_SIZE];
    struct lk_wifi_download_io io={&t,exchange,ready,pause_us,0};assert(lk_wifi_download(&io,&b,w,sizeof(w),&s)==-8 && !t.calls);ram[28]&=~8;
    if(argc==2){FILE *f=fopen(argv[1],"rb");assert(f && !fseek(f,0,SEEK_END));long size=ftell(f);assert(size>0 && size<8*1024*1024);rewind(f);
        void *p=malloc(size);assert(p && fread(p,1,size,f)==(size_t)size);fclose(f);assert(!lk_wifi_bundle_open(p,size,&b));downloads(&b);free(p);
    }else assert(argc==1);
    return 0;
}
