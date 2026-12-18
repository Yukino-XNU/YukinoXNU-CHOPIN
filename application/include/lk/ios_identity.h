#pragma once
/* Local iOS boot identity = SHA-384 of the pinned 20H392 BuildManifest.plist.
 * This is NOT an authenticated iBoot/IM4M trust assertion. */
static const unsigned char lk_ios_boot_manifest[48] = {
    0xcb, 0x41, 0x7e, 0x7f, 0xe2, 0x72, 0x2e, 0xb9, 0xfa, 0x95, 0xdd, 0xb9,
    0x94, 0xfc, 0x3e, 0xbf, 0xf4, 0x0c, 0xcf, 0xc1, 0x5c, 0xd5, 0xa5, 0x6a,
    0x17, 0xfd, 0xf1, 0x08, 0xb5, 0x14, 0xdd, 0x5a, 0xc5, 0x8a, 0xad, 0x2f,
    0x6f, 0x2c, 0xfb, 0x80, 0x91, 0x98, 0x74, 0x89, 0xf2, 0xdb, 0x40, 0x86,
};
static const char lk_ios_product[] = "iPhone10,3";
static const char lk_ios_board[] = "D22AP";
static const char lk_ios_target[] = "D22";
/* Firmware protocol compatibility ID; not the MT6985 hardware ID. */
static const unsigned lk_ios_chip_id = 0x8015U;
/* Local development identity, not a hardware ECID. */
static const unsigned long long lk_ios_development_id = 0x963ecc0762b044bULL;
/* Development-only identity metadata, not radio resources or Apple credentials. */
static const char lk_ios_development_serial[] = "YKN0762B044B";
static const unsigned char lk_ios_development_wifi[6] = {0x2e, 0x6e, 0x10, 0x7b, 0xfa, 0x10};
static const unsigned char lk_ios_development_bluetooth[6] = {0xe6, 0xac, 0xb7, 0xa9, 0xa9, 0x30};
/* UI facts from the matching DeviceTree; no Apple hardware resources. */
static const struct { char name[32]; unsigned char data[128]; unsigned size; }
lk_ios_product_ui[] = {
    {"product-name", "\x69\x50\x68\x6f\x6e\x65\x20\x58\x00", 9},
    {"product-description", "\x69\x50\x68\x6f\x6e\x65\x20\x58\x00", 9},
    {"compatible-device-fallback", "\x69\x50\x68\x6f\x6e\x65\x39\x2c\x32\x00", 10},
    {"compatible-app-variant", "\x30\x00", 2},
    {"artwork-scale-factor", "\x03\x00\x00\x00", 4},
    {"artwork-device-idiom", "\x70\x68\x6f\x6e\x65\x00", 6},
    {"artwork-device-subtype", "\x84\x09\x00\x00", 4},
    {"artwork-display-gamut", "\x50\x33\x00", 3},
    {"artwork-dynamic-displaymode", "\x30\x00", 2},
};
