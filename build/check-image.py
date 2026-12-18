#!/usr/bin/env python3
"""Validate our raw AArch64 boot payload; this does not validate Android boot.img."""
import argparse
from pathlib import Path
import struct


def validate(data):
    if len(data) < 64:
        raise ValueError("truncated ARM64 Image header")
    code0, code1, offset, size, flags, r2, r3, r4, magic, pe = struct.unpack_from(
        "<IIQQQQQQII", data
    )
    if code0 & 0xFC000000 != 0x14000000:
        raise ValueError("entry is not an AArch64 immediate branch")
    displacement = code0 & 0x03FFFFFF
    if displacement & (1 << 25):
        displacement -= 1 << 26
    target = displacement * 4
    if not 64 <= target < len(data):
        raise ValueError("entry branch is outside executable payload")
    if magic != 0x644D5241 or size != len(data):
        raise ValueError("invalid ARM64 magic or image_size")
    if offset != 0x80000 or flags != 8:
        raise ValueError("unexpected load offset or flags")
    if any((code1, r2, r3, r4, pe)):
        raise ValueError("reserved header fields must be zero")
    return size


def validate_relocations(data):
    """Raw lk has no relocation pass: reject absolute in-image pointers.

    --emit-relocs preserves link-time evidence in ELF only, not in lk.bin.
    Debug-section absolute references are expected and do not reach the phone.
    """
    if len(data) < 64:
        raise ValueError("truncated ELF header")
    header = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
    if header[0][:6] != b"\x7fELF\x02\x01" or header[1:3] != (2, 183):
        raise ValueError("expected linked little-endian AArch64 ELF64")
    offset, width, count = header[6], header[11], header[12]
    if width != 64 or not count or offset + width * count > len(data):
        raise ValueError("invalid ELF section table")
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, offset + i * width) for i in range(count)]
    # Low-page ADD/LDST relocations accompany PC-relative ADRP; absolute
    # pointer/MOVW/dynamic/GOT/TLS relocations have no runtime support here.
    allowed = {0, 260, 261, 262, 273, 274, 275, 276, 277, 278, 279, 280, 282, 283, 284, 285, 286, 299}
    checked = 0
    for section in sections:
        if section[1] != 4:
            continue
        start, size, target, entry_size = section[4], section[5], section[7], section[9]
        if target >= count or entry_size != 24 or size % 24 or start + size > len(data):
            raise ValueError("invalid ELF relocation section")
        if section[2] & 2:
            raise ValueError("dynamic relocations are unsupported by raw lk")
        if not sections[target][2] & 2:
            continue
        for at in range(start, start + size, 24):
            address, info, _ = struct.unpack_from("<QQq", data, at)
            kind = info & 0xffffffff
            if kind not in allowed:
                raise ValueError(f"unsupported image relocation {kind} at 0x{address:x}; absolute pointers cannot relocate")
            checked += 1
    if not checked:
        raise ValueError("missing allocated-section relocation evidence; link with --emit-relocs")
    return checked


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--elf", type=Path, help="also reject relocations unsupported by the raw loader")
    args = parser.parse_args()
    try:
        size = validate(args.image.read_bytes())
        if args.elf: validate_relocations(args.elf.read_bytes())
    except (ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
    print(f"ARM64 Image validated: {size} bytes")


if __name__ == "__main__":
    main()
