#!/usr/bin/env bash
# Separate QEMU-only model validation. No physical devices or flashing.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT="${OUT:-out/m21b-qemu-model}"
LLVM="${LLVM:-/usr/local/swift/usr/bin}"
mkdir -p "$OUT"
src=(build/tests/m21b_gic_qemu_entry.S build/tests/m21b_gic_qemu_entry.c platform/mediatek/MT6893/gic_hw.c platform/mediatek/MT6893/gic_runtime.c application/fdt/fdt.c application/fdt/resources.c application/runtime/memory.c)
objs=()
for s in "${src[@]}"; do
    o="$OUT/$(basename "$s").o"
    "$LLVM/clang" --target=aarch64-none-elf -march=armv8-a -O2 -g -ffreestanding -fno-builtin -fpie -fvisibility=hidden -ffunction-sections -fdata-sections -mgeneral-regs-only -mstrict-align -Wall -Wextra -Werror -Iapplication/include -Iplatform/mediatek/MT6893/include -c "$s" -o "$o"
    objs+=("$o")
done
"$LLVM/ld.lld" -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs "${objs[@]}" -o "$OUT/model.elf"
"$LLVM/llvm-objcopy" -O binary "$OUT/model.elf" "$OUT/model.bin"
python3 build/check-image.py "$OUT/model.bin" --elf "$OUT/model.elf"
if ! command -v qemu-system-aarch64 >/dev/null; then
    echo 'BLOCKED: qemu-system-aarch64 unavailable; model compiled but NOT EXECUTED' | tee "$OUT/qemu.log"
    exit 77
fi
qemu-system-aarch64 --version | tee "$OUT/qemu-version.txt"
timeout 30s qemu-system-aarch64 -M virt,gic-version=3 -cpu cortex-a57 -smp 4 -m 256M -nographic -monitor none -serial none -no-reboot -semihosting-config enable=on,target=native -kernel "$OUT/model.bin" 2>&1 | tee "$OUT/qemu.log"
grep -Fx 'PASS M21B QEMU GICv3 model' "$OUT/qemu.log"
