#!/bin/bash
set -e
IPAD=/mnt/d/IOS/YukinoXNU-Official-Dev/store16_stage/ipad
SDK=/root/yx/panvk-metal/sdks/iPhoneOS16.5.sdk
mkdir -p /tmp/sb_ext "$IPAD/out"
7z e -y -o/tmp/sb_ext /root/yx/ios20h392-root.img 'YukinoRoot/System/Library/CoreServices/SpringBoard.app/SpringBoard' >/dev/null
cp -f /tmp/sb_ext/SpringBoard "$IPAD/SpringBoard.orig"
/usr/bin/clang -target arm64-apple-ios16.0 -isysroot "$SDK" -fobjc-arc -O2 -Wall -c "$IPAD/libyukino_sb16.m" -o /tmp/libyukino_sb16.o
/usr/bin/ld64.lld-18 -arch arm64 -platform_version ios 16.0 16.0 -syslibroot "$SDK" -dylib -install_name /usr/lib/libyukino_sb16.dylib -adhoc_codesign -o "$IPAD/out/libyukino_sb16.dylib" /tmp/libyukino_sb16.o -lSystem -lobjc -framework Foundation
python3 "$IPAD/inject_dylib_macho.py" "$IPAD/SpringBoard.orig" "$IPAD/out/SpringBoard" /usr/lib/libyukino_sb16.dylib
ls -lh "$IPAD/out/libyukino_sb16.dylib" "$IPAD/out/SpringBoard"
