/* SPDX-License-Identifier: MIT
 * Test keybag DER encoding adapted from dipa-studio ios-sweet 45263bee51df.
 * The full MIT notice is retained in application/xnu/kernel_keystore.cpp.
 */
#pragma once

enum {
    /* Scalar AKS state is a bitmask; MKB lock state is a separate enum.
     * Pinned 20H392 MKBDeviceUnlockedSinceBoot tests bit2; MCPasscodeManager
     * isPasscodeSet compares MKBGetDeviceLockState against3, not0.
     * These values describe ONLY our opt-in, unprotected test bag. */
    LK_XNU_TEST_AKS_STATE = 4,
    LK_XNU_TEST_MKB_NO_PASSCODE = 3,
};

/* MobileKeyBag is also queried by mobile services such as SpringBoard.
 * Opening the connection is not permission to change a bag. */
static inline int lk_xnu_test_keybag_public_selector(unsigned selector)
{
    switch(selector){
    case 0: /* connection handshake */
    case 7:case 10:case 11:case 14:case 17:case 23:case 35:case 103: /* read-only state/handle */
        return 1;
    default:return 0;
    }
}

static inline unsigned lk_xnu_test_keybag_state(unsigned char *out,unsigned capacity)
{
    static const struct {const char *key;unsigned char value;} fields[]={
        {"ss",LK_XNU_TEST_AKS_STATE},{"sls",LK_XNU_TEST_MKB_NO_PASSCODE},
        {"sb",0},{"sfa",0},{"sgs",0},{"sas",0},{"sgpe",0},{"srcd",0},
    };
    unsigned need=2;
    for(unsigned i=0;i<sizeof(fields)/sizeof(fields[0]);++i){
        unsigned len=0;while(fields[i].key[len])++len;
        need+=len+7;
    }
    if(!out || capacity<need)return 0;
    unsigned n=0;out[n++]=0x31;out[n++]=(unsigned char)(need-2);
    for(unsigned i=0;i<sizeof(fields)/sizeof(fields[0]);++i){
        unsigned len=0;while(fields[i].key[len])++len;
        out[n++]=0x30;out[n++]=(unsigned char)(len+5);
        out[n++]=0x0c;out[n++]=(unsigned char)len;
        for(unsigned j=0;j<len;++j)out[n++]=(unsigned char)fields[i].key[j];
        out[n++]=2;out[n++]=1;out[n++]=fields[i].value;
    }
    return n;
}
