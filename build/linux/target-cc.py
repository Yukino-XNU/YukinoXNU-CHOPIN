#!/usr/bin/env python3
"""Linux-native cross compiler for the experimental source-only ARM64 profile."""
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]


def arguments(args, root=ROOT):
    result = [arg for arg in args
              if arg != "-enable-trivial-auto-var-init-zero-knowing-it-will-be-removed-from-clang"]
    if not any(flag in result for flag in ("-c", "-E", "-S", "-fsyntax-only")):
        result += ["--ld-path=" + str(root / "build/tools/xnu-linux/bin/arm64-apple-darwin22-ld")]
    # Bootstrap hardware/console helpers can run before SIMD ownership and
    # normal exception handling are established. Ordinary structure copies
    # must not silently become FP/NEON instructions or unaligned wide accesses.
    sources = [Path(arg) for arg in args if arg.endswith(".c")]
    if any("/libkern/yukino/" in str(path) or
           ("/osfmk/arm64/" in str(path) and path.name.startswith("yukino_")) for path in sources):
        result += ["-mgeneral-regs-only", "-mstrict-align"]
    if any("/libkern/crypto/" in str(path) or "/bsd/yukino_hfs/" in str(path) for path in sources):
        result += ["-Oz"]
    # LLVM otherwise lowers Mach-O global destructors to userspace __cxa_atexit.
    # The kernel uses its own __mod_term_func lifecycle, including kext unload.
    if any(arg.endswith((".cpp", ".cc", ".cxx")) for arg in result):
        result += ["-mllvm", "-disable-atexit-based-global-dtor-lowering"]
    return ["--target=arm64-apple-macos13.5", "-DYUKINO_EXPERIMENTAL_CLANG=1",
            "-include", str(root / "build/linux/compiler-compat.h"), *result]


if __name__ == "__main__":
    cc = ROOT / "build/tools/llvm/usr/lib/llvm-18/bin/clang"
    os.execv(str(cc), [str(cc), *arguments(sys.argv[1:])])
