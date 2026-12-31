#!/bin/bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SDK="${IOS_SDK:-/path/to/iPhoneOS16.5.sdk}"
OUT_DIR="${OUT_DIR:-$SCRIPT_DIR/out}"

if [ ! -d "$SDK" ]; then
  echo "error: IOS_SDK directory not found: $SDK" >&2
  echo "usage: IOS_SDK=/path/to/iPhoneOS16.5.sdk $0" >&2
  exit 1
fi

mkdir -p "$OUT_DIR"
/usr/bin/clang -target arm64-apple-ios16.0 -isysroot "$SDK" -fobjc-arc -O2 -Wall -Wextra \
  -c "$SCRIPT_DIR/libyukino_ci16.m" -o "$OUT_DIR/libyukino_ci16.o"
/usr/bin/ld64.lld-18 -arch arm64 -platform_version ios 16.0 16.0 -syslibroot "$SDK" \
  -dylib -install_name /usr/lib/libyukino_ci16.dylib -adhoc_codesign \
  -o "$OUT_DIR/libyukino_ci16.dylib" "$OUT_DIR/libyukino_ci16.o" \
  -lSystem -lobjc -framework Foundation -framework CoreImage
ls -lh "$OUT_DIR/libyukino_ci16.dylib"
sha256sum "$OUT_DIR/libyukino_ci16.dylib"
