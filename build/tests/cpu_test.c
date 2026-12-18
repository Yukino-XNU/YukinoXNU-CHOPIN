#include <assert.h>
#include <stdio.h>
#include <lk/cpu.h>

int main(void)
{
    lk_u32 cores, pes;
    assert(!lk_cpu_dsu110_decode(0x277,&cores,&pes) && cores==8 && pes==8);
    assert(!lk_cpu_dsu110_decode(0x200,&cores,&pes) && cores==1 && pes==1);
    assert(!lk_cpu_dsu110_decode(0x37b,&cores,&pes) && cores==12 && pes==24);
    const lk_u64 invalid[]={0,~(lk_u64)0,0x2ff,0x27c,0x390,0x207};
    for (unsigned int i=0;i<sizeof(invalid)/sizeof(invalid[0]);++i) {
        assert(lk_cpu_dsu110_decode(invalid[i],&cores,&pes)==-1 && !cores && !pes);
    }
    assert(lk_cpu_dsu110_decode(0x277,0,&pes)==-1);
    assert(lk_cpu_ticks_to_us(26000000,26000000)==1000000);
    assert(lk_cpu_ticks_to_us(26,26000000)==1);
    assert(lk_cpu_ticks_to_us(1,26000000)==0);
    assert(lk_cpu_ticks_to_us(123,0)==0);
    assert(lk_cpu_ticks_to_us(~(lk_u64)0,1)==~(lk_u64)0);
    puts("CPU hardware: DSU-110 core/PE count fields and counter conversion passed");
    return 0;
}
