/* Original iOS 16 Apple80211 ioctl adapter; no private kernel class ABI used. */
#pragma once
#include <lk/types.h>
#define LK_WIFI_IOS_GET 0xc02869c9UL
#define LK_WIFI_IOS_SET 0x802869c8UL
#define LK_WIFI_IOS_MEDIA 0xc02c6938UL
#define LK_WIFI_IOS_DATA_MAX 8192U
#define LK_WIFI_IOS_SCAN_BYTES 5456U
struct lk_wifi_ios_request {
    char name[16];lk_u32 type,value,length,padding;lk_u64 data;
};
struct lk_wifi_ios_state {unsigned enabled;unsigned char country[2];unsigned station;};
/* Returns BSD errno values. No scan/association/key success is fabricated. */
int lk_wifi_ios_get(const struct lk_wifi_ios_state *,unsigned,void *,unsigned,unsigned *);
struct lk_wifi_station_status;
/* Dispatch by query ID, never by errno aliases: native Darwin ENOTSUP and
 * EOPNOTSUPP differ for this kernel KPI, unlike some host environments. */
int lk_wifi_ios_query(const struct lk_wifi_ios_state *,const struct lk_wifi_station_status *,unsigned,void *,unsigned,unsigned *);
int lk_wifi_ios_power(const void *,unsigned,unsigned *);
int lk_wifi_ios_scan(const void *,unsigned);
/* iOS packs ifmediareq to44 bytes; native XNU uses40/48 for32/64-bit.
 * Return one truthful IEEE80211/AUTO media word, with link inactive. */
unsigned lk_wifi_ios_media_size(lk_u64);
int lk_wifi_ios_media(void *,unsigned,lk_u64 *,unsigned *);
