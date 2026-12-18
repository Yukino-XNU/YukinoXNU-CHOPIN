#include <lk/xnu_frame_refs.h>
#include <lk/xnu_surface_use.h>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <mutex>
#include <thread>
static std::atomic<unsigned> alive{0},destroyed{0};
struct Surface {
    std::atomic<unsigned> refs{1};
    lk_u32 use[2]={};
    unsigned value;
    explicit Surface(unsigned n):value(n){++alive;}
    void retain(){assert(refs.fetch_add(1)>0);}
    void beginDisplayUse(){assert(!lk_surface_use_adjust(use,1,1));}
    void endDisplayUse(){assert(!lk_surface_use_adjust(use,1,-1));}
    void release(){unsigned old=refs.fetch_sub(1);assert(old);if(old==1){assert(!use[0] && !use[1]);--alive;++destroyed;delete this;}}
};
using Frame=YukinoFrameRefs<Surface,4>;
int main()
{
    lk_u32 categories[2]={};
    assert(lk_surface_use_adjust(categories,0,-1)==-1);
    assert(lk_surface_use_adjust(categories,2,1)==-1);
    assert(!lk_surface_use_adjust(categories,0,1) && categories[0]==1);
    assert(!lk_surface_use_adjust(categories,1,1) && categories[1]==1);
    assert(!lk_surface_use_adjust(categories,0,-1) && categories[1]==1);
    categories[0]=~(lk_u32)0;assert(lk_surface_use_adjust(categories,0,1)==-1);
    Surface *slots[4]={};
    {
        Frame incoming;incoming.adopt(0,new Surface(42));incoming.exchange(slots);
    }
    {
        Frame drawing;drawing.snapshot(slots);
        assert(drawing[0]->use[1]==2);
        {Frame replacement;replacement.exchange(slots);} /* Producer and table dropped the old frame. */
        assert(alive==1 && drawing[0]->value==42); /* Still valid across the delayed display. */
        assert(drawing[0]->use[1]==1); /* Not reusable until the delayed read ends. */
    }
    assert(!alive);
    {
        Frame base;base.adopt(0,new Surface(10));base.adopt(1,new Surface(11));base.exchange(slots);
    }
    {
        Frame overlay;overlay.adopt(1,new Surface(12));overlay.exchangeSlot(1,slots);
        assert(slots[0]->value==10 && slots[1]->value==12);
        assert(slots[0]->use[1]==1 && slots[1]->use[1]==1);
    }
    {Frame empty;empty.exchange(slots);}
    assert(!alive);
    unsigned previous=destroyed;
    std::mutex lock;
    std::atomic<bool> done{false};
    std::thread producer([&]{
        for(unsigned n=1;n<=20000;++n){
            Frame incoming;incoming.adopt(n%4,new Surface(n));
            {std::lock_guard<std::mutex> held(lock);incoming.exchange(slots);}
        }
        done=true;
    });
    std::thread consumer([&]{
        do{
            Frame drawing;
            {std::lock_guard<std::mutex> held(lock);drawing.snapshot(slots);}
            for(unsigned i=0;i<4;++i)if(drawing[i])assert(drawing[i]->value && drawing[i]->refs>0 && __atomic_load_n(drawing[i]->use+1,__ATOMIC_ACQUIRE)>0);
        }while(!done);
    });
    producer.join();consumer.join();{Frame empty;empty.exchange(slots);}
    assert(!alive && destroyed==previous+20000);
    puts("Frame references: delayed presentation, superseded frame and 20000 concurrent scene changes passed");
}
