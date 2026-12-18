#!/usr/bin/env python3
"""Discover product makefiles; device.mk explicitly includes its SoC makefile."""
import argparse
import json
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parent.parent
NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]*\Z")


def products(root=ROOT):
    result = {}
    for path in sorted((root / "devices").rglob("device.mk")):
        if not path.resolve().is_relative_to((root / "devices").resolve()):
            raise ValueError(f"device configuration outside devices: {path}")
        name = path.parent.name
        if not NAME.fullmatch(name):
            raise ValueError(f"invalid product name: {name}")
        aliases = []
        for line in path.read_text().splitlines():
            match = re.fullmatch(r"\s*DEVICE_ALIASES\s*:=\s*([A-Za-z0-9_ -]*?)(?:\s*#.*)?", line)
            if match:
                aliases += match[1].split()
        for key in (name, *aliases):
            if not NAME.fullmatch(key) or key in result:
                raise ValueError(f"invalid or duplicate product/alias: {key}")
            result[key] = (name, path.relative_to(root))
    return result


def resolve(product, root=ROOT):
    if not NAME.fullmatch(product):
        raise ValueError("product must contain only letters, numbers, underscores and hyphens")
    try:
        return products(root)[product]
    except KeyError:
        raise ValueError(f"unknown product: {product}; run ./build.sh --list") from None


def configuration(path):
    path = Path(path).resolve()
    if path.name != "device.mk" or not path.is_relative_to((ROOT / "devices").resolve()) or not path.is_file():
        raise ValueError("configuration must be an existing devices/.../device.mk")
    output = subprocess.check_output([
        "make", "--no-print-directory", "-s", "-f", "build/config.mk",
        "DEVICE_CONFIG=" + str(path.relative_to(ROOT)),
    ], cwd=ROOT, text=True)
    result = json.loads(output)
    if result["DEVICE_CONFIG"] != str(path.relative_to(ROOT)):
        raise ValueError("device configuration changed during evaluation")
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    group = p.add_mutually_exclusive_group(required=True)
    group.add_argument("--resolve")
    group.add_argument("--list", action="store_true")
    group.add_argument("--emit", nargs="*")
    a = p.parse_args()
    if a.resolve:
        print(resolve(a.resolve)[1])
    elif a.list:
        for name, path in sorted(set(products().values())):
            print(f"{name}\t{path}")
    else:
        print(json.dumps(dict(v.split("=", 1) for v in a.emit)))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as e:
        raise SystemExit(str(e)) from e
