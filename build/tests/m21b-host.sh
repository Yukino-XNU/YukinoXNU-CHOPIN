#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT="${OUT:-out/m21b-host}"
FDT="${FDT:-build/tests/fixtures/chopin-live.fdt}"
mkdir -p "$OUT"
common=(-std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined -fno-pie -no-pie -Iapplication/include -Iplatform/mediatek/MT6893/include)
sources=(platform/mediatek/MT6893/gic_hw.c platform/mediatek/MT6893/gic_runtime.c application/fdt/fdt.c application/fdt/resources.c)
sha256sum "$FDT" | tee "$OUT/fixture.sha256"
for t in gic_hw_test gic_runtime_test gic_hw_guard_test; do
    extra=(); if [ "$t" = gic_hw_guard_test ]; then extra=(application/pstore/pmsg_diag.c); fi
    "${CC:-cc}" "${common[@]}" "build/tests/$t.c" "${sources[@]}" "${extra[@]}" -o "$OUT/$t"
    "$OUT/$t" "$FDT" | tee "$OUT/$t.log"
done
