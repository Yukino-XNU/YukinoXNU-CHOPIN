#pragma once
/* Local frame snapshots own their surfaces until presentation finishes.
 * The caller locks the shared slots; releases happen outside that lock. */
template<class Surface, unsigned Count> class YukinoFrameRefs {
    Surface *held[Count] = {};
public:
    ~YukinoFrameRefs() { for(unsigned i=0;i<Count;++i)if(held[i]){held[i]->endDisplayUse();held[i]->release();} }
    Surface *operator[](unsigned i) const { return held[i]; }
    void adopt(unsigned i,Surface *surface) {
        if(surface)surface->beginDisplayUse();
        if(held[i]){held[i]->endDisplayUse();held[i]->release();}
        held[i]=surface;
    }
    void snapshot(Surface *const *slots) {
        for(unsigned i=0;i<Count;++i){
            Surface *next=slots[i];if(next)next->retain();
            adopt(i,next);
        }
    }
    void exchange(Surface **slots) {
        for(unsigned i=0;i<Count;++i)exchangeSlot(i,slots);
    }
    void exchangeSlot(unsigned i,Surface **slots) {
        Surface *old=slots[i];slots[i]=held[i];held[i]=old;
    }
    YukinoFrameRefs() = default;
    YukinoFrameRefs(const YukinoFrameRefs &) = delete;
    YukinoFrameRefs &operator=(const YukinoFrameRefs &) = delete;
};
