#include <lk/buttons.h>
#include <assert.h>
#include <stdio.h>
static unsigned sample(struct lk_buttons *s,unsigned keys,lk_u64 now)
{return lk_buttons_update(s,keys,now,30);}
int main(void)
{
    struct lk_buttons s={0};
    assert(!sample(&s,1,1) && !sample(&s,1,31) && !s.stable); /* Boot-held power. */
    assert(!sample(&s,0,32) && !sample(&s,0,62));
    assert(!sample(&s,1,63) && !sample(&s,0,70)); /* Bounce. */
    assert(!sample(&s,1,80) && !sample(&s,1,109));
    assert(sample(&s,1,110)==1 && s.stable==1);
    assert(!sample(&s,1,10000)); /* Hold without repeat. */
    assert(!sample(&s,3,10001));
    assert(sample(&s,3,10031)==2 && s.stable==3); /* Independent chord. */
    assert(!sample(&s,2,10032));
    assert(sample(&s,2,10062)==1 && s.stable==2); /* Release, no phantom up. */
    assert(sample(&s,~0U,10063)==2 && !s.stable); /* Transport fault releases. */
    assert(!sample(&s,2,10064) && !sample(&s,2,10100)); /* Still held, no new down. */
    assert(!sample(&s,0,10101) && !sample(&s,0,10131));
    assert(!sample(&s,6,10132));
    assert(sample(&s,6,10162)==6 && s.stable==6); /* Both volumes. */
    assert(!sample(&s,0,10163));
    assert(sample(&s,0,10193)==6 && !s.stable);
    puts("Buttons: press/release, independent debounce, boot hold, chords and faults passed");
}
