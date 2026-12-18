#!/usr/bin/env python3
"""Compile a PIC Darwin test PID 1 into a SHA-256 ad-hoc signed Mach-O."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess

ROOT = Path(__file__).resolve().parent.parent
PAGE = 0x4000
BASE = 0x100000000
CODE = 0x400


def text_section(obj):
    if len(obj) < 32:
        raise ValueError("truncated object")
    magic, cpu, subtype, kind, count, size, _, _ = struct.unpack_from("<8I", obj)
    if (magic, cpu, subtype, kind) != (0xfeedfacf, 0x100000c, 0, 1) or size > len(obj)-32:
        raise ValueError("plain ARM64 Mach-O object required")
    at, text, symbols = 32, None, None
    for _ in range(count):
        if at+8 > 32+size:
            raise ValueError("truncated command")
        cmd, length = struct.unpack_from("<II", obj, at)
        if length < 8 or length % 8 or length > 32+size-at:
            raise ValueError("invalid command length")
        if cmd == 0x19:
            if length < 72:
                raise ValueError("truncated segment")
            sections = struct.unpack_from("<I", obj, at+64)[0]
            if length != 72+80*sections:
                raise ValueError("invalid section table")
            for section in range(sections):
                s = at+72+80*section
                name, seg, va, length_s, offset, _, _, relocs = struct.unpack_from("<16s16sQQIIII", obj, s)
                if relocs or offset > len(obj) or length_s > len(obj)-offset:
                    raise ValueError("relocations or invalid section range")
                if (name.rstrip(b"\0"), seg.rstrip(b"\0")) == (b"__text", b"__TEXT"):
                    if text is not None:
                        raise ValueError("duplicate text section")
                    text = (va, obj[offset:offset+length_s], section+1)
                elif length_s:
                    raise ValueError("only PIC text is supported")
        elif cmd == 2:
            if length != 24:
                raise ValueError("invalid symbol table")
            symbols = struct.unpack_from("<4I", obj, at+8)
        at += length
    if at != 32+size or text is None or symbols is None:
        raise ValueError("missing text or symbols")
    symoff, nsyms, stroff, strsize = symbols
    if symoff+16*nsyms > len(obj) or stroff+strsize > len(obj):
        raise ValueError("invalid symbols")
    entries = []
    for index in range(nsyms):
        string, kind, section, _, value = struct.unpack_from("<IBBHQ", obj, symoff+16*index)
        if string >= strsize:
            raise ValueError("invalid symbol name")
        name = obj[stroff+string:stroff+strsize].split(b"\0", 1)[0]
        if name == b"_start" and kind == 0x0f and section == text[2]:
            entries.append(value-text[0])
    if len(entries) != 1 or not 0 <= entries[0] < len(text[1]) or entries[0] % 4:
        raise ValueError("one aligned global _start required")
    return text[1], entries[0]


def signature(image):
    ident = b"org.yukinoxnu.test-init\0"
    hashes = b"".join(hashlib.sha256(image[i:i+4096]).digest() for i in range(0, len(image), 4096))
    # CS_ADHOC | CS_HARD | CS_KILL: invalid executable pages must kill PID 1.
    cd = struct.pack(">9I4BI", 0xfade0c02, 88+len(ident)+len(hashes), 0x20400, 0x302,
                     88+len(ident), 88, 0, len(hashes)//32, len(image), 32, 2, 0, 12, 0)
    cd += struct.pack(">IIIQQQQ", 0, 0, 0, 0, 0, len(image), 1)
    cd += ident+hashes
    return struct.pack(">5I", 0xfade0cc0, 20+len(cd), 1, 0, 20)+cd


def segment(name, va, size, offset, length, prot, section=b""):
    return struct.pack("<II16sQQQQIIII", 0x19, 72+len(section), name, va, size,
                       offset, length, prot, prot, bool(section), 0)+section


def executable(obj):
    code, start = text_section(obj)
    if CODE+len(code) > PAGE:
        raise ValueError("test init must fit in one 16 KiB text segment")
    sigsize = len(signature(bytes(PAGE)))
    section = struct.pack("<16s16sQQIIIIIIII", b"__text", b"__TEXT", BASE+CODE, len(code),
                          CODE, 2, 0, 0, 0x80000400, 0, 0, 0)
    state = [0]*33
    state[32] = BASE+CODE+start
    commands = [segment(b"__PAGEZERO", 0, BASE, 0, 0, 0),
                segment(b"__TEXT", BASE, PAGE, 0, PAGE, 5, section),
                segment(b"__LINKEDIT", BASE+PAGE, PAGE, PAGE, sigsize, 1),
                struct.pack("<4I33QII", 5, 288, 6, 68, *state, 0, 0),
                struct.pack("<4I", 0x1d, 16, PAGE, sigsize)]
    lc = b"".join(commands)
    if 32+len(lc) > CODE:
        raise ValueError("load commands overlap text")
    image = bytearray(PAGE)
    image[:32+len(lc)] = struct.pack("<8I", 0xfeedfacf, 0x100000c, 0, 2, len(commands), len(lc), 1, 0)+lc
    image[CODE:CODE+len(code)] = code
    result = bytes(image)+signature(image)
    # IOKit's RAMDisk length is expressed in 4 KiB units. Keep the signature
    # inside the device, and align the backing image for either kernel page size.
    return result+bytes(-len(result) % PAGE)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "out/xnu/user/init")
    parser.add_argument("--clang", type=Path, default=ROOT / "build/tools/llvm/usr/lib/llvm-18/bin/clang")
    parser.add_argument("--source", type=Path, default=ROOT / "xnu/user/init.S")
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    source = args.source.resolve()
    obj = args.output.with_suffix(".o")
    subprocess.run([str(args.clang), "--target=arm64-apple-macos13.5", "-c", str(source), "-o", str(obj)], check=True)
    image = executable(obj.read_bytes())
    args.output.write_bytes(image)
    args.output.with_suffix(".json").write_text(json.dumps({
        "kind": "self-compiled static test PID 1; not Apple launchd", "entitlements": False,
        "signature": "ad-hoc SHA-256; no Apple signing identity", "source_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
        "size": len(image), "sha256": hashlib.sha256(image).hexdigest()}, indent=2)+"\n")
    print(f"test PID 1: {args.output} ({len(image)} bytes)")


if __name__ == "__main__":
    main()
