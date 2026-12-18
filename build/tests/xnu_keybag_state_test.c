#include <lk/xnu_keybag_state.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    unsigned char data[130],small[130];
    memset(data,0xa5,sizeof(data));memset(small,0xa5,sizeof(small));
    unsigned size=lk_xnu_test_keybag_state(data+1,sizeof(data)-2);
    assert(size>2 && size<128 && data[0]==0xa5 && data[size+1]==0xa5);
    assert(!lk_xnu_test_keybag_state(NULL,sizeof(data)));
    assert(!lk_xnu_test_keybag_state(small+1,size-1));
    for(unsigned i=0;i<sizeof(small);++i)assert(small[i]==0xa5);
    const unsigned char *p=data+1,*end=p+size;
    assert(*p++==0x31);assert(*p++==size-2);
    unsigned fields=0,ss=~0U,sls=~0U;
    /* Independent bounded DER reader, matching the actual MobileKeyBag
     * decoder's key lookups rather than comparing serialized byte offsets. */
    while(p<end){
        assert(end-p>=2 && *p++==0x30);unsigned n=*p++;
        assert((unsigned)(end-p)>=n);const unsigned char *record_end=p+n;
        assert(n>=5 && *p++==0x0c);unsigned keylen=*p++;
        assert((unsigned)(record_end-p)==keylen+3);const unsigned char *key=p;p+=keylen;
        assert(*p++==2 && *p++==1);unsigned value=*p++;
        if(keylen==2 && !memcmp(key,"ss",2))ss=value;
        else if(keylen==3 && !memcmp(key,"sls",3))sls=value;
        else assert(!value);
        assert(p==record_end);++fields;
    }
    assert(fields==8 && p==end);
    /* Exact 20H392 consumers: MKBGetDeviceLockState returns sls;
     * MCPasscodeManager isPasscodeSet does (sls != 3). Old sls=0 failed. */
    assert((0!=3) && !(sls!=3));
    assert(!(ss&1) && (ss&4) && ss==LK_XNU_TEST_AKS_STATE);
    const unsigned reads[]={0,7,14,17,35,103};
    const unsigned sensitive[]={2,3,5,6,9,10,11,12,13,15,26,27,42,55,101,102,~0U};
    for(unsigned i=0;i<sizeof(reads)/sizeof(reads[0]);++i)assert(lk_xnu_test_keybag_public_selector(reads[i]));
    for(unsigned i=0;i<sizeof(sensitive)/sizeof(sensitive[0]);++i)assert(!lk_xnu_test_keybag_public_selector(sensitive[i]));
    puts("XNU test keybag: bounded DER decode reports no-passcode and unlocked-since-boot consistently");
}
