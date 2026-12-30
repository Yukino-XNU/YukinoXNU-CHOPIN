#!/bin/bash
set -e
SDK=/root/yx/panvk-metal/sdks/iPhoneOS16.5.sdk
IPAD_DIR=/mnt/d/IOS/YukinoXNU-Official-Dev/store16_stage/ipad
OUT="$IPAD_DIR/out"
mkdir -p "$OUT"

cp -f "$IPAD_DIR/yukino_ipad_server.h" /root/yx/store16_stage/src/yukino_ipad_server.h
python3 "$IPAD_DIR/patch_anisetted_ipad.py"

AA_INC=$(dirname $(dirname $(find /root/yx/store16_stage -name export.h 2>/dev/null | head -n 1)))
echo "=== Compiling redwood_anisetted.ipad (AA_INC=$AA_INC) ==="
clang++ -target arm64-apple-ios16.0 -isysroot "$SDK" \
  -std=c++20 -fobjc-arc -O2 -Wno-deprecated-declarations -Wno-format -Wno-unused-function \
  -I/root/yx/store16_stage/src \
  -I"$AA_INC" \
  -I/root/yx/store16_stage/deps/apple-auth-0.1.6/include \
  -I/root/yx/store16_stage/deps/mbedtls-3.6.2/include \
  -c /root/yx/store16_stage/src/redwood_anisetted.mm \
  -o /root/yx/store16_stage/build/anisetted/redwood_anisetted.o

ld64.lld-18 -arch arm64 -platform_version ios 16.0 16.0 -adhoc_codesign \
  -syslibroot "$SDK" \
  -o /tmp/redwood_anisetted.raw \
  /root/yx/store16_stage/build/anisetted/redwood_anisetted.o \
  /root/yx/store16_stage/build/anisetted/redwood_fp_enroll.o \
  /root/yx/store16_stage/build/anisetted/libapple_auth_adi_016_arm64.a \
  /root/yx/store16_stage/build/anisetted/libmbedcrypto_arm64.a \
  /root/yx/store16_stage/build/anisetted/libmbedx509_arm64.a \
  -lobjc -lc++ -lSystem -lz -framework Foundation -framework CoreFoundation -framework Security

python3 "$IPAD_DIR/sign_entitlements.py" /tmp/redwood_anisetted.raw "$OUT/redwood_anisetted.ipad" com.redwood.anisetted "$IPAD_DIR/yukino_ipad.entitlements"
chmod 0755 "$OUT/redwood_anisetted.ipad"
ls -lh "$OUT/redwood_anisetted.ipad"
sha256sum "$OUT/redwood_anisetted.ipad"
