#include <platform/keyprobe.h>
#include <lk/memu.h>
#include <stdio.h>
#include <string.h>

static unsigned pass, fail;
static void V(const char *n,int ok){if(ok){++pass;printf("PASS  %s\n",n);}else{++fail;printf("FAIL  %s\n",n);}}

struct sim {
    lk_u64 now;
    lk_u64 step;
    lk_u64 last;
    int rollback_at;
    int stall;
    unsigned samples;
    unsigned emits;
    int emit_fail_at;
    int pressed_mode;
    unsigned sample_times[600];
};
static lk_u64 st(void *c){struct sim*s=c; if(s->stall)return s->now; if(s->rollback_at && (int)s->samples>=s->rollback_at) return s->now>100?s->now-100:0; s->now+=s->step; return s->now;}
static int sm(void *c,lk_u32 *p,lk_u32 *raw){
    struct sim*s=c; ++s->samples; if(s->samples<600)s->sample_times[s->samples-1]=(unsigned)s->now;
    *raw=0xFFFF;
    if(s->pressed_mode==1 && s->samples>=20 && s->samples<=30){*p=LK_KEY_UP;*raw=0xFFFE;}
    else if(s->pressed_mode==2){*p=LK_KEY_UP;*raw=0xFFFE;}
    else *p=0;
    return 0;
}
static int em(void *c,unsigned char stage,lk_u64 a,lk_u64 b,lk_u64 c3,lk_u64 d){struct sim*s=c;(void)stage;(void)a;(void)b;(void)c3;(void)d;++s->emits; if(s->emit_fail_at && (int)s->emits>=s->emit_fail_at)return -1; return 0;}

int main(void){
    struct sim s; struct lk_keyprobe_ops o={&s,sm,st,em}; struct lk_keyprobe_result r;
    /* A/C: normal window, no key -> timeout; polls bounded; interval ~50 ticks */
    memset(&s,0,sizeof s); s.step=1; s.pressed_mode=0;
    int rc=lk_keyprobe_engine_run(&o,1000,1000000,512,&r);
    V("no key -> timeout", rc==KEYPROBE_STATE_TIMEOUT && r.state==KEYPROBE_STATE_TIMEOUT);
    V("normal poll count within hard budget", r.polls>0 && r.polls<=512);
    V("samples are spaced in time", s.samples>2 && s.sample_times[2]>=s.sample_times[1]);

    /* B: release -> press -> release confirms */
    memset(&s,0,sizeof s); s.step=1; s.pressed_mode=1;
    rc=lk_keyprobe_engine_run(&o,1000,1000000,512,&r);
    V("release->press->release confirms", rc==KEYPROBE_STATE_CONFIRMED && r.state==KEYPROBE_STATE_CONFIRMED);
    V("confirmed after a release edge", s.samples>=5 && r.last_pressed==0);

    /* D/G: counter stall exits via independent spin budget */
    memset(&s,0,sizeof s); s.stall=1;
    rc=lk_keyprobe_engine_run(&o,1000,1000,512,&r);
    V("stalled counter bounded", rc==KEYPROBE_STATE_ERR_BUDGET);
    V("stall made no unbounded wait", s.samples<=2);

    /* E: counter rollback refused */
    memset(&s,0,sizeof s); s.step=1; s.rollback_at=3;
    rc=lk_keyprobe_engine_run(&o,1000,100000,512,&r);
    V("counter rollback refused", rc==KEYPROBE_STATE_ERR_COUNTER);

    /* F: frequency and deadline overflow */
    memset(&s,0,sizeof s); rc=lk_keyprobe_engine_run(&o,0,1000,512,&r);
    V("zero frequency refused", rc==KEYPROBE_STATE_ERR_ARG);
    memset(&s,0,sizeof s); rc=lk_keyprobe_engine_run(&o,~(lk_u64)0/2,1000,512,&r);
    V("frequency anomaly refused", rc<0);
    memset(&s,0,sizeof s); s.now=~(lk_u64)0-100; rc=lk_keyprobe_engine_run(&o,1000,1000,512,&r);
    V("deadline overflow refused", rc==KEYPROBE_STATE_ERR_OVERFLOW);

    /* H: BEGIN PMSG failure means zero samples */
    memset(&s,0,sizeof s); s.step=1; s.emit_fail_at=1;
    rc=lk_keyprobe_engine_run(&o,1000,1000,512,&r);
    V("PMSG begin failure zero samples", rc==KEYPROBE_STATE_ERR_PMSG && s.samples==0);

    /* poll budget exhaustion is explicit (small test budget) */
    memset(&s,0,sizeof s); s.step=1; s.pressed_mode=0;
    rc=lk_keyprobe_engine_run(&o,1000,1000000,2,&r);
    V("hard poll budget exhausted", rc==KEYPROBE_STATE_ERR_BUDGET && r.polls<=2);

    printf("SUMMARY pass=%u fail=%u\n",pass,fail); return fail?1:0;
}
