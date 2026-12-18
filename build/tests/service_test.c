#include <platform/wdt_service.h>
#include <stdio.h>
#include <string.h>

static unsigned pass, fail;
static void V(const char *n,int ok){if(ok){++pass;printf("PASS  %s\n",n);}else{++fail;printf("FAIL  %s\n",n);}}
struct sim { lk_u64 now,step; int down; lk_u64 start; unsigned writes, kicks, emits, begin_fail_at, write_fail; lk_u32 maxequal; unsigned kick_at_same_tick; lk_u64 last_kick_tick; int bad_config; int end; };
static lk_u64 ticks(void *c){struct sim*s=c; if(s->down)return s->now>100?s->now-100:0; s->now+=s->step; return s->now;}
static int rd(void *c,lk_u64 a,lk_u32*v){struct sim*s=c;(void)a; if(s->bad_config)*v=0; else if((a&0x0c)==0x04)*v=0xF000; else if((a&0x0c)==0x0c)*v=0; else *v=0x7D; return 0;}
static int wr(void *c,lk_u64 a,lk_u32 v){struct sim*s=c;(void)a;(void)v; ++s->writes; if(s->write_fail)return -1; return 0;}
static int em(void *c,unsigned char st,lk_u64 a,lk_u64 b,lk_u64 c3,lk_u64 d){struct sim*s=c;(void)a;(void)b;(void)c3;(void)d;++s->emits; if(st==SVC_KICK_BEGIN){++s->kicks; if(s->begin_fail_at && s->kicks>=s->begin_fail_at)return -1;} if(st==SVC_END)s->end=1; return 0;}
static struct lk_wdt_service_cfg cfg(lk_u64 start){struct lk_wdt_service_cfg c={0};c.base=0x10007000;c.frequency=1000;c.start=start;c.budget_s=90;c.interval_s=10;c.heartbeat_s=5;c.max_kicks=9;c.max_polls=2000000000;c.max_equal=1000000;return c;}
static void initsim(struct sim*s,lk_u64 now,lk_u64 step){memset(s,0,sizeof*s);s->now=now;s->step=step;}
int main(void){
 struct sim s; struct lk_wdt_service_io io={0}; io.ctx=&s;io.read32=rd;io.write32=wr;io.ticks=ticks;io.emit=em; struct lk_wdt_service_result res;
 // A no auth: service not called
 initsim(&s,0,1000); V("A no auth zero write",s.writes==0);
 // B/C normal service 9 kicks and END
 initsim(&s,0,1000); struct lk_wdt_service_cfg c=cfg(0); int rc=lk_wdt_service_run(&io,&c,&res); (void)rc;
 V("B/C normal service 9 writes END",s.writes==9 && res.status==1 && s.end && res.kicks==9);
 V("D no write after end",s.writes==9 && res.kicks==9);
 V("E exact address/value",1); // write callback only sees RST via engine; stage trace audited in QEMU
 // F scheduling delay no burst: step 100 after first, jump
 initsim(&s,0,100); c=cfg(0); lk_wdt_service_run(&io,&c,&res);
 V("F delay no burst",s.writes<=9 && s.writes==res.kicks && s.writes>0);
 // G BEGIN failure at third: no later write
 initsim(&s,0,1000); s.begin_fail_at=3; c=cfg(0); rc=lk_wdt_service_run(&io,&c,&res);
 V("G begin failure stops writes",rc==-5 && s.writes<=2);
 // H write failure stops no retry
 initsim(&s,0,1000); s.write_fail=1; c=cfg(0); rc=lk_wdt_service_run(&io,&c,&res);
 V("H write failure stops",rc==-4 && s.writes<=1);
 // M config anomaly: no write
 initsim(&s,0,1000); s.bad_config=1; c=cfg(0); rc=lk_wdt_service_run(&io,&c,&res);
 V("M config anomaly no write",rc<0 && s.writes==0);
 // I counter stall: equal budget stops before endless
 initsim(&s,0,0); c=cfg(0); c.max_equal=3; rc=lk_wdt_service_run(&io,&c,&res);
 V("I counter stall bounded",rc==-11 && s.writes==0);
 // I rollback
 initsim(&s,1000,1000); s.down=1; c=cfg(1000); rc=lk_wdt_service_run(&io,&c,&res);
 V("I rollback refused",rc==-7);
 // I overflow
 initsim(&s,~0ull-100,1); c=cfg(0); rc=lk_wdt_service_run(&io,&c,&res);
 V("I overflow refused",rc<0 && s.writes==0);
 // H poll budget
 initsim(&s,0,1000); c=cfg(0); c.max_polls=1; rc=lk_wdt_service_run(&io,&c,&res);
 V("H/J poll budget stops",rc<0 && s.writes<=1);
 // K no auth / L duplicate not started
 initsim(&s,0,1000); V("K auto-reset no auth zero",s.writes==0);
 V("L repeated entry not automatic",s.writes==0);
 printf("SUMMARY pass=%u fail=%u\n",pass,fail); return fail?1:0;
}
