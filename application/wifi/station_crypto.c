/* WPA2 PRF/HMAC and RFC3394 key unwrap. Primitives come from pinned BearSSL;
 * no passphrase, PMK, PTK or GTK is ever logged or exported to BSD. */
#include <lk/wifi_station.h>
#include <string.h>
#ifdef KERNEL
#include "../crypto/yukino_bearssl/inc/bearssl_hash.h"
#include "../crypto/yukino_bearssl/inc/bearssl_block.h"
#else
#include <bearssl_hash.h>
#include <bearssl_block.h>
#endif
#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
void lk_wifi_wpa_hmac(const void *key,unsigned kn,const void *data,unsigned n,unsigned char *out)
{
    unsigned char k[64]={0},pad[64],inner[20];br_sha1_context h;
    if(kn>64){br_sha1_init(&h);br_sha1_update(&h,key,kn);br_sha1_out(&h,k);}else memcpy(k,key,kn);
    for(unsigned i=0;i<64;++i)pad[i]=k[i]^0x36;
    br_sha1_init(&h);br_sha1_update(&h,pad,64);br_sha1_update(&h,data,n);br_sha1_out(&h,inner);
    for(unsigned i=0;i<64;++i)pad[i]=k[i]^0x5c;
    br_sha1_init(&h);br_sha1_update(&h,pad,64);br_sha1_update(&h,inner,20);br_sha1_out(&h,out);
    lk_wifi_secret_clear(k,sizeof(k));lk_wifi_secret_clear(pad,sizeof(pad));
    lk_wifi_secret_clear(inner,sizeof(inner));lk_wifi_secret_clear(&h,sizeof(h));
}
void lk_wifi_wpa_ptk(const unsigned char *pmk,const unsigned char *a,const unsigned char *b,
                   const unsigned char *anonce,const unsigned char *snonce,unsigned char *out)
{
    unsigned char input[100],digest[20];const char label[]="Pairwise key expansion";
    unsigned n=sizeof(label);memcpy(input,label,n);
    int first=memcmp(a,b,6)<0;memcpy(input+n,first ? a:b,6);memcpy(input+n+6,first ? b:a,6);n+=12;
    first=memcmp(anonce,snonce,32)<0;memcpy(input+n,first ? anonce:snonce,32);memcpy(input+n+32,first ? snonce:anonce,32);n+=64;
    for(unsigned i=0,at=0;at<64;++i){input[n]=(unsigned char)i;lk_wifi_wpa_hmac(pmk,32,input,n+1,digest);
        unsigned bytes=64-at<20 ? 64-at:20;memcpy(out+at,digest,bytes);at+=bytes;}
    lk_wifi_secret_clear(input,sizeof(input));lk_wifi_secret_clear(digest,sizeof(digest));
}
int lk_wifi_wpa_unwrap(const unsigned char *key,const void *input,unsigned bytes,void *output,unsigned *used)
{
    if(!key || !input || !output || !used || bytes<24 || bytes>512 || (bytes&7) || *used<bytes-8)return -1;
    unsigned char r[512],a[8],block[16],iv[16];br_aes_ct_cbcdec_keys aes;
    memcpy(a,input,8);memcpy(r,(const unsigned char *)input+8,bytes-8);unsigned n=bytes/8-1;
    br_aes_ct_cbcdec_init(&aes,key,16);
    for(int j=5;j>=0;--j)for(unsigned i=n;i>0;--i){
        unsigned t=n*(unsigned)j+i;memcpy(block,a,8);
        for(unsigned k=0;k<8;++k)block[7-k]^=(unsigned char)((lk_u64)t>>(8*k));
        memcpy(block+8,r+(i-1)*8,8);memset(iv,0,16);br_aes_ct_cbcdec_run(&aes,iv,block,16);
        memcpy(a,block,8);memcpy(r+(i-1)*8,block+8,8);
    }
    unsigned bad=0;for(unsigned i=0;i<8;++i)bad|=a[i]^0xa6;
    if(!bad){memcpy(output,r,bytes-8);*used=bytes-8;}else *used=0;
    lk_wifi_secret_clear(r,sizeof(r));lk_wifi_secret_clear(a,sizeof(a));lk_wifi_secret_clear(block,sizeof(block));
    lk_wifi_secret_clear(iv,sizeof(iv));lk_wifi_secret_clear(&aes,sizeof(aes));return bad ? -1:0;
}
#if defined(__clang__)
#pragma clang attribute pop
#endif
