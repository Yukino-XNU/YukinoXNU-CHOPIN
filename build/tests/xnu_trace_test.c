#include <lk/xnu_trace.h>
#include <lk/endian.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    struct lk_memory_map map = {.bank_count=1,.reserved_count=3,
        .banks={{0x40000000,0x20000000}},
        .reserved={{0x40080000,0x100000},{0x5e000000,0x10000},{0x42000000,0x2000000}}};
    struct lk_xnu_trace_config cfg = {.callback=0x40081000,.code={0x40080000,0x100000},
        .framebuffer={0x5e000000,0x10000},.io={0x08000000,0x2000000}};
    struct lk_memory_range kernel = {0x42000000,0x1c000000};
    unsigned char data[LK_XNU_TRACE_SIZE];
    assert(!lk_xnu_trace_build(data,&cfg,&map,kernel,0x44000000));
    assert(lk_read_le64(data)==LK_XNU_TRACE_MAGIC && lk_read_le64(data+8)==cfg.callback);
    assert(lk_read_le64(data+16)==0x44000000 && !lk_read_le64(data+24));
    assert(lk_read_le64(data+32)==3 && lk_read_le64(data+40)==0x40000000);
    assert(lk_read_le64(data+56)==0x5e000000 && lk_read_le64(data+80)==2);
    for (unsigned mode=0; mode<11; ++mode) {
        struct lk_xnu_trace_config bad=cfg; struct lk_memory_map m=map;
        lk_u64 stack=0x44000000;
        if (mode==0) bad.callback++;
        if (mode==1) bad.callback=0x40000000;
        if (mode==2) bad.code.size=0x4000000;
        if (mode==3) bad.framebuffer.base=0x42000000;
        if (mode==4) bad.io.base=0x40000000;
        if (mode==5) m.reserved_count=1;
        if (mode==6) m.bank_count=LK_MEMORY_MAX_BANKS+1;
        if (mode==7) stack=0;
        if (mode==8) stack++;
        if (mode==9) bad.io=(struct lk_memory_range){0,0};
        if (mode==10) m.reserved_count=2;
        memset(data,0xaa,sizeof(data));
        assert(lk_xnu_trace_build(data,&bad,&m,kernel,stack));
        for (unsigned i=0;i<sizeof(data);++i) assert(!data[i]);
    }
    /* 64-bit physical kernel and stack, as in corot's reserved low 4 GiB. */
    kernel=(struct lk_memory_range){0x140000000,0x100000000};
    map.reserved[2]=(struct lk_memory_range){0x140000000,0x2000000};
    assert(!lk_xnu_trace_build(data,&cfg,&map,kernel,0x142000000));
    assert(lk_read_le64(data+16)==0x142000000);
    /* A framebuffer in the overall RAM aperture needs no additional mapping
     * for physical-only entry tracing. It still may not alias live code/data. */
    kernel=(struct lk_memory_range){0x5d000000,0x2000000};
    map.reserved[2]=kernel;
    assert(lk_xnu_trace_build(data,&cfg,&map,kernel,0x5d004000));
    cfg.physical_only=1;
    kernel.size=0x100000;
    assert(!lk_xnu_trace_build(data,&cfg,&map,kernel,0x5d004000));
    assert(lk_read_le64(data+24)==LK_XNU_TRACE_PHYSICAL && !lk_read_le64(data+32));
    kernel.size=0x2000000; /* Actual allocation overlap remains forbidden. */
    assert(lk_xnu_trace_build(data,&cfg,&map,kernel,0x5d004000));
    for(unsigned i=0;i<sizeof(data);++i)assert(!data[i]);
    cfg.physical_only=0;cfg.framebuffer_ram=1;
    cfg.aperture=(struct lk_memory_range){0x42000000,0x1e000000};
    kernel=(struct lk_memory_range){0x42000000,0x2000000};map.reserved[2]=kernel;
    assert(!lk_xnu_trace_build(data,&cfg,&map,kernel,0x44000000));
    assert(lk_read_le64(data+64)==3); /* Verify existing RAM framebuffer TTE. */
    for(unsigned mode=0;mode<5;++mode){
        struct lk_xnu_trace_config bad=cfg;
        if(mode==0)bad.physical_only=1;
        if(mode==1)bad.aperture.size=0x1000000;
        if(mode==2)bad.aperture.base=0x40000000; /* Code would alias aperture. */
        if(mode==3)bad.framebuffer.base=0x43000000; /* Actual allocation overlap. */
        if(mode==4)bad.framebuffer_ram=2;
        memset(data,0xaa,sizeof(data));
        assert(lk_xnu_trace_build(data,&bad,&map,kernel,0x44000000));
        for(unsigned i=0;i<sizeof(data);++i)assert(!data[i]);
    }
    puts("XNU trace: bounds, ownership, mapping overlap, fail clearing and >4GiB stack passed");
}
