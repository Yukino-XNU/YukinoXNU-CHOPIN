#!/usr/bin/env python3
"""Build XNU's SETUP tools as native ELF, separately from the target kernel."""
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]


def arguments(args, root=ROOT):
    result = []
    index = 0
    while index < len(args):
        if args[index] == "-isysroot":
            index += 2
            continue
        if args[index].startswith("-mmacosx-version-min="):
            index += 1
            continue
        result.append(args[index])
        index += 1
    source = root / "build/tools/cctools-source/cctools"
    include = root / "build/linux/include"
    result += ["-D_GNU_SOURCE", "-DHAVE_BCMP=1", "-DHAVE_BCOPY=1", "-DHAVE_BZERO=1",
               "-DHAVE_INDEX=1", "-DHAVE_RINDEX=1", "-I" + str(source / "include"),
               "-I" + str(source / "include/foreign"), "-I" + str(include),
               "-include", str(include / "host.h")]
    if not any(flag in args for flag in ("-c", "-E", "-S", "-fsyntax-only")):
        objects = root / "build/tools/xnu-linux/obj/cctools"
        result += [str(objects / "libmacho/.libs/libmacho.a"),
                   str(objects / "libstuff/.libs/libstuff.a"),
                   "-Wl,-l:libbsd.so.0", "-luuid"]
    return result


if __name__ == "__main__":
    cc = ROOT / "build/tools/llvm/usr/lib/llvm-18/bin/clang"
    os.execv(str(cc), [str(cc), *arguments(sys.argv[1:])])
