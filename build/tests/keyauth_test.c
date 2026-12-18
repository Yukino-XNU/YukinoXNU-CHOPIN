#include <platform/keyauth.h>
#include <stdio.h>
#include <string.h>

static unsigned pass, fail;
static void V(const char *n, int ok){ if(ok){++pass;printf("PASS  %s\n",n);} else {++fail;printf("FAIL  %s\n",n);} }
#define T 1000000ull

int main(void)
{
    struct lk_key_auth a;
    const lk_u64 deb=10000;
    /* normal release, press, release */
    lk_key_auth_init(&a, LK_KEY_POWER, 0, deb, 100*T);
    V("initial no confirm", lk_key_auth_update(&a,0,1) == 0 && !a.confirmed);
    V("release debounce", lk_key_auth_update(&a,0,deb+2) == 0);
    V("exact power press arms only", lk_key_auth_update(&a,LK_KEY_POWER,deb+20000) == 0 &&
      lk_key_auth_update(&a,LK_KEY_POWER,deb+40000) == 0 && !a.confirmed);
    V("release confirms once", lk_key_auth_update(&a,0,deb+60000) == 0 &&
      lk_key_auth_update(&a,0,deb+80000) == 1 && a.confirmed);
    V("no second confirm", lk_key_auth_update(&a,LK_KEY_POWER,deb+100000) == -3);

    /* startup held power: release -> rearm required, no confirm from held state */
    lk_key_auth_init(&a, LK_KEY_POWER, 0, deb, 100*T);
    lk_key_auth_update(&a,LK_KEY_POWER,1);
    V("startup held no confirm", lk_key_auth_update(&a,LK_KEY_POWER,deb+2)==0 && !a.confirmed);
    lk_key_auth_update(&a,0,deb+20000);
    V("release after held does not confirm", lk_key_auth_update(&a,0,deb+40000)==0 && !a.confirmed);
    V("new press after release arms only", lk_key_auth_update(&a,LK_KEY_POWER,deb+60000)==0 &&
      lk_key_auth_update(&a,LK_KEY_POWER,deb+80000)==0 && !a.confirmed);
    V("new release confirms once", lk_key_auth_update(&a,0,deb+100000)==0 &&
      lk_key_auth_update(&a,0,deb+120000)==1 && a.confirmed);

    /* chords never confirm */
    lk_key_auth_init(&a, LK_KEY_POWER, 0, deb, 100*T);
    lk_key_auth_update(&a,0,1); lk_key_auth_update(&a,0,deb+2);
    V("power+up chord not confirm", lk_key_auth_update(&a,LK_KEY_POWER|LK_KEY_UP,deb+20000)==0 &&
      lk_key_auth_update(&a,LK_KEY_POWER|LK_KEY_UP,deb+40000)==0 && !a.confirmed);

    /* bounce must not confirm */
    lk_key_auth_init(&a, LK_KEY_POWER, 0, deb, 100*T);
    lk_key_auth_update(&a,0,1); lk_key_auth_update(&a,0,deb+2);
    for (int i=0;i<20;i++) lk_key_auth_update(&a, (i&1)?LK_KEY_POWER:0, deb+1000+i*100);
    V("bounce no false confirm", !a.confirmed);

    /* invalid sample refuses and cannot manufacture press */
    lk_key_auth_init(&a, LK_KEY_POWER, 0, deb, 100*T);
    lk_key_auth_update(&a,0,1); lk_key_auth_update(&a,0,deb+2);
    V("invalid sample refused", lk_key_auth_update(&a,0x80,deb+20000) == -2 && !a.confirmed && a.failed);

    /* timeout */
    lk_key_auth_init(&a, LK_KEY_POWER, 0, deb, 100*T);
    lk_key_auth_update(&a,0,1); lk_key_auth_update(&a,0,deb+2);
    V("timeout refuses", lk_key_auth_update(&a,LK_KEY_POWER,100*T) == -1 && !a.confirmed && a.expired);

    /* no event no auth */
    lk_key_auth_init(&a, LK_KEY_POWER, 0, deb, 100*T);
    V("no event no auth", lk_key_auth_update(&a,0,1)==0 && !a.confirmed);

    /* RAM reinit zeroes authorization */
    lk_key_auth_init(&a, LK_KEY_POWER, 0, deb, 100*T);
    lk_key_auth_update(&a,0,1); lk_key_auth_update(&a,0,deb+2);
    lk_key_auth_update(&a,LK_KEY_POWER,deb+20000); lk_key_auth_update(&a,LK_KEY_POWER,deb+40000);
    lk_key_auth_update(&a,0,deb+60000); lk_key_auth_update(&a,0,deb+80000);
    V("confirmed before reset", a.confirmed);
    lk_key_auth_init(&a, LK_KEY_POWER, 0, deb, 100*T);
    V("RAM reinit state zero", !a.confirmed && !a.expired && !a.failed && a.edges.armed == 0);

    /* release and re-press after a confirmation isn't possible; module is one-shot */
    printf("SUMMARY pass=%u fail=%u\n", pass, fail);
    return fail ? 1 : 0;
}
