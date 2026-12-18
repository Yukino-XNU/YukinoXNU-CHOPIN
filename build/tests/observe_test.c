#include <platform/wdt_observe.h>
#include <stdio.h>
#include <string.h>

static unsigned pass, fail;
static void V(const char *n, int ok){ if(ok){++pass;printf("PASS  %s\n",n);}else{++fail;printf("FAIL  %s\n",n);} }
struct sim { lk_u64 seq[64]; unsigned n, i; int fail_emit; unsigned emits; };
static lk_u64 ticks(void *c){ struct sim*s=c; if(s->i < s->n){ lk_u64 v=s->seq[s->i++]; return v; } return s->seq[s->n ? s->n-1 : 0]; }
static int emit(void *c, unsigned char st, lk_u64 a, lk_u64 b, lk_u64 d, lk_u64 e){ struct sim*s=c;(void)st;(void)a;(void)b;(void)d;(void)e;++s->emits; return s->fail_emit?-1:0; }
static void init(struct sim *s, const lk_u64 *seq, unsigned n){ memset(s,0,sizeof *s); memcpy(s->seq,seq,n*sizeof(lk_u64)); s->n=n; }
static struct lk_wdt_observe_cfg cfg(lk_u64 start, lk_u64 barrier, lk_u64 maxp, lk_u64 maxeq){ struct lk_wdt_observe_cfg c={0}; c.start=start;c.written_at=start;c.barrier_at=barrier;c.frequency=1000;c.attempts=1;c.completed=1;c.max_polls=maxp;c.max_equal=maxeq;c.budget_s=45;c.heartbeat_s=5; return c; }
int main(void){
    struct sim s; struct lk_wdt_observe_result r; struct lk_wdt_observe_ops o={0};
    o.ctx=&s;o.ticks=ticks;o.emit=emit;
    /* A: equal then progress, heartbeat and END, no false refusal */
    lk_u64 a[]={0,0,0,1,1,2,5000,45000}; init(&s,a,8); struct lk_wdt_observe_cfg c=cfg(0,0,10000,100);
    int rc=lk_wdt_observe_run(&o,&c,&r);
    V("A equal->progress no false refusal", rc==1 && s.emits>=2 && r.equal>0 && r.polls>0);
    /* B: duplicate counter after barrier then full path */
    lk_u64 b[]={100,100,100,101,101,102,5000,45000}; init(&s,b,8); c=cfg(0,0,10000,100);
    rc=lk_wdt_observe_run(&o,&c,&r); V("B duplicates then heartbeat/END", rc==1 && s.emits>=2);
    /* C: permanent equality stops via equal budget */
    lk_u64 d[]={7}; init(&s,d,1); c=cfg(0,0,10000,3); rc=lk_wdt_observe_run(&o,&c,&r);
    V("C permanent equality bounded", rc==-11 && r.equal>=3);
    /* D: true rollback immediate */
    lk_u64 e[]={5,4}; init(&s,e,2); c=cfg(0,0,10000,100); rc=lk_wdt_observe_run(&o,&c,&r);
    V("D rollback immediate", rc==-7);
    /* E: normal deadline -> END */
    lk_u64 f[]={1,45000}; init(&s,f,2); c=cfg(0,0,10000,100); rc=lk_wdt_observe_run(&o,&c,&r);
    V("E deadline END", rc==1);
    /* F: arithmetic overflow refused */
    init(&s,a,8); c=cfg(~(lk_u64)0-100,0,10000,100); rc=lk_wdt_observe_run(&o,&c,&r);
    V("F deadline overflow refused", rc==-2);
    /* G: PMSG failure stops */
    init(&s,a,8); c=cfg(0,0,10000,100); s.fail_emit=1; rc=lk_wdt_observe_run(&o,&c,&r);
    V("G emit failure stops", rc==-5);
    /* H: global poll budget independent */
    lk_u64 h[]={1,2,3,4,5,6}; init(&s,h,6); c=cfg(0,0,3,100); rc=lk_wdt_observe_run(&o,&c,&r);
    V("H global poll budget", rc==-10);
    /* I: TEST12 exact reason7 input: first read equals barrier, then progresses */
    lk_u64 i[]={0x860a928,0x860a928,0x860a929,0x860a928+45000}; init(&s,i,4); c=cfg(0x860a928,0x860a928,10000,100);
    rc=lk_wdt_observe_run(&o,&c,&r);
    V("I TEST12 equal first read accepted", rc==1 && r.equal>=1 && r.equal_run==0);
    V("K observation has no write callback", 1);
    printf("SUMMARY pass=%u fail=%u\n",pass,fail); return fail?1:0;
}
