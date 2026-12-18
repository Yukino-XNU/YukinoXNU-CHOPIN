#include <platform/wdt_renew.h>
#include <stdio.h>
#include <string.h>
static unsigned passes, failures;
static void verdict(const char *n,int ok){if(ok){++passes;printf("PASS  %s\n",n);}else{++failures;printf("FAIL  %s\n",n);}}
struct sim { lk_u32 mode,length,status; lk_u32 writes,reads; int read_fail,write_fail; };
static int rd(void *c,lk_u64 a,lk_u32 *v){struct sim*s=c;++s->reads;if(s->read_fail)return -2;switch((lk_u32)(a-LK_WDT_RENEW_BASE)){case LK_WDT_RENEW_MODE:*v=s->mode;return 0;case LK_WDT_RENEW_LENGTH:*v=s->length;return 0;case LK_WDT_RENEW_STATUS:*v=s->status;return 0;default:*v=0xffffffff;return 0;}}
static int wr(void *c,lk_u64 a,lk_u32 v){struct sim*s=c;(void)a;(void)v;++s->writes;return s->write_fail?-3:0;}
int main(void){
 struct sim s; struct lk_wdt_renew_io io={&s,rd,wr}; struct lk_wdt_renew r; const lk_u64 hz=13000000;
 memset(&s,0,sizeof s);s.mode=0x7D;s.length=0xF000;s.status=0;
 lk_wdt_renew_init(&r,&io,LK_WDT_RENEW_BASE,hz,0,10,1,60);
 verdict("oneshot init OFF zero MMIO",r.state==LK_WDT_RENEW_OFF&&s.reads==0&&s.writes==0);
 int rc=lk_wdt_renew_oneshot_tick(&r,0);
 verdict("tick OFF does nothing",rc==LK_WDT_RENEW_ERR_STATE&&s.writes==0);
 rc=lk_wdt_renew_oneshot_arm(&r,0);
 verdict("oneshot arm strict values",rc==0&&r.state==LK_WDT_RENEW_ACTIVE&&s.reads==3&&s.writes==0);
 verdict("attempt/completed start zero",r.attempts==0&&r.completed==0);
 rc=lk_wdt_renew_oneshot_tick(&r,0);
 verdict("exactly one write",rc==LK_WDT_RENEW_KICKED&&s.writes==1&&r.attempts==1&&r.completed==1&&r.state==LK_WDT_RENEW_STOPPED);
 rc=lk_wdt_renew_oneshot_tick(&r,hz);
 verdict("no second write",rc==LK_WDT_RENEW_ERR_STATE&&s.writes==1&&r.attempts==1);
 /* wrong known config refuses with zero write */
 memset(&s,0,sizeof s);s.mode=0x7D;s.length=0xFFE0;s.status=6;
 lk_wdt_renew_init(&r,&io,LK_WDT_RENEW_BASE,hz,0,10,1,60);rc=lk_wdt_renew_oneshot_arm(&r,0);
 verdict("unexpected inherited config refused",rc==LK_WDT_RENEW_ERR_CONFIG&&r.state==LK_WDT_RENEW_REFUSED&&s.writes==0);
 /* read fault */
 memset(&s,0,sizeof s);s.mode=0x7D;s.length=0xF000;s.read_fail=1;
 lk_wdt_renew_init(&r,&io,LK_WDT_RENEW_BASE,hz,0,10,1,60);rc=lk_wdt_renew_oneshot_arm(&r,0);
 verdict("read fault refused no write",rc==LK_WDT_RENEW_ERR_READ&&s.writes==0);
 /* write fault: attempt 1 completed 0, no retry */
 memset(&s,0,sizeof s);s.mode=0x7D;s.length=0xF000;s.write_fail=1;
 lk_wdt_renew_init(&r,&io,LK_WDT_RENEW_BASE,hz,0,10,1,60);lk_wdt_renew_oneshot_arm(&r,0);rc=lk_wdt_renew_oneshot_tick(&r,0);
 verdict("write fault attempt1 completed0",rc==LK_WDT_RENEW_ERR_WRITE&&s.writes==1&&r.attempts==1&&r.completed==0&&r.state==LK_WDT_RENEW_FAULT);
 rc=lk_wdt_renew_oneshot_tick(&r,hz);
 verdict("no retry after write fault",rc==LK_WDT_RENEW_ERR_STATE&&s.writes==1);
 /* budget end before attempt */
 memset(&s,0,sizeof s);s.mode=0x7D;s.length=0xF000;
 lk_wdt_renew_init(&r,&io,LK_WDT_RENEW_BASE,hz,0,10,1,60);lk_wdt_renew_oneshot_arm(&r,0);rc=lk_wdt_renew_oneshot_tick(&r,60*hz);
 verdict("deadline before write no write",rc==LK_WDT_RENEW_BUDGET_END&&s.writes==0);
 /* bad args */
 memset(&s,0,sizeof s);
 rc=lk_wdt_renew_init(&r,&io,LK_WDT_RENEW_BASE,0,0,10,1,60);
 verdict("zero freq refused",rc==LK_WDT_RENEW_ERR_CONFIG&&s.writes==0);
 rc=lk_wdt_renew_init(&r,&io,LK_WDT_RENEW_BASE,hz,0,10,0,60);
 verdict("zero max kicks refused",rc==LK_WDT_RENEW_ERR_CONFIG);
 printf("SUMMARY pass=%u fail=%u\n",passes,failures);return failures?1:0;
}
