#!/usr/bin/env python3
"""Pack raw ARM64 Mach-O, optional RAM disk and arguments for lk, without addresses."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile

HEADER = struct.Struct("<8sII10Q")

CHOPIN_MAX_IMAGE_SIZE = 0x03000000
CHOPIN_MAX_HIGHEST_VA = 0xfffffe0009000000
CHOPIN_MAX_DATA_VMSIZE = 0x00400000
CHOPIN_XNU_BASE_VA = 0xfffffe0006000000


def validate_xnu_macho_redlines(kernel_bytes):
    magic, cpu, subtype, _, ncmds, _, _, _ = struct.unpack_from("<8I", kernel_bytes, 0)
    if (magic, cpu, subtype) != (0xfeedfacf, 0x0100000c, 0):
        raise ValueError("plain ARM64 Mach-O required for red-line validation")
    off = 32
    segs = []
    for _ in range(ncmds):
        if off + 8 > len(kernel_bytes):
            raise ValueError("truncated Mach-O load command")
        cmd, cmdsize = struct.unpack_from("<2I", kernel_bytes, off)
        if cmdsize < 8 or off + cmdsize > len(kernel_bytes):
            raise ValueError("invalid Mach-O load command size")
        if cmd == 0x19:
            if cmdsize < 72:
                raise ValueError("truncated LC_SEGMENT_64 command")
            segname = kernel_bytes[off + 8:off + 24].split(b"\0", 1)[0].decode("ascii", errors="replace")
            vmaddr, vmsize = struct.unpack_from("<2Q", kernel_bytes, off + 24)
            segs.append((segname, vmaddr, vmsize))
        off += cmdsize
    nonzero = [(name, va, vs) for name, va, vs in segs if vs > 0]
    if not nonzero:
        raise ValueError("Mach-O has no non-zero LC_SEGMENT_64 segments")
    for name, va, vs in segs:
        if name == "__DATA" and vs > CHOPIN_MAX_DATA_VMSIZE:
            raise ValueError(
                f"RED LINE VIOLATION: XNU __DATA vmsize {vs:#x} > {CHOPIN_MAX_DATA_VMSIZE:#x} "
                "(remove large static .bss buffers and use dynamic kmem_alloc)"
            )
    highest_va = max(va + vs for _, va, vs in nonzero)
    in_chopin_va = any(CHOPIN_XNU_BASE_VA <= va < 0xfffffe0008000000 for _, va, _ in nonzero)
    if in_chopin_va:
        image_size = ((highest_va - CHOPIN_XNU_BASE_VA) + 0x3fff) & ~0x3fff
        if highest_va >= CHOPIN_MAX_HIGHEST_VA:
            raise ValueError(
                f"RED LINE VIOLATION: XNU highest_va {highest_va:#018x} >= {CHOPIN_MAX_HIGHEST_VA:#018x}"
            )
        if image_size >= CHOPIN_MAX_IMAGE_SIZE:
            raise ValueError(
                f"RED LINE VIOLATION: XNU image.size {image_size:#x} >= {CHOPIN_MAX_IMAGE_SIZE:#x}"
            )
        return highest_va, image_size
    return highest_va, None


def pack(kernel, ramdisk=b"", command_line="-v keepsyms=1", compress="none"):
    if not 32 <= len(kernel) <= 512 * 1024 * 1024:
        raise ValueError("bounded raw Mach-O required")
    magic, cpu, subtype, kind = struct.unpack_from("<4I", kernel)
    if (magic, cpu, subtype) != (0xfeedfacf, 0x0100000c, 0) or kind not in (2, 5):
        raise ValueError("plain ARM64 Mach-O required; compressed/arm64e/fileset inputs unsupported")
    validate_xnu_macho_redlines(kernel)
    if len(ramdisk) > 128 * 1024 * 1024:
        raise ValueError("RAM disk exceeds 128 MiB")
    command = command_line.encode("ascii")
    if len(command) >= 608 or any(ch < 32 or ch > 126 for ch in command):
        raise ValueError("command line must be printable ASCII and at most 607 bytes")
    command += b"\0"
    data = bytearray(HEADER.size)

    def append(blob, align=16):
        if not blob:
            return 0
        data.extend(bytes((-len(data)) % align))
        offset = len(data)
        data.extend(blob)
        return offset

    kernel_blob = kernel
    if compress == "lz4":
        with tempfile.NamedTemporaryFile(suffix=".macho") as tf:
            tf.write(kernel)
            tf.flush()
            kernel_blob = subprocess.check_output(["lz4", "-9", "--content-size", "--no-frame-crc", "-c", tf.name])
        if len(kernel_blob) < 19 or kernel_blob[:4] != b"\x04\x22\x4d\x18" or not (kernel_blob[4] & 0x08) or struct.unpack_from("<Q", kernel_blob, 6)[0] != len(kernel):
            raise ValueError("lz4 frame missing content-size header")
    elif compress != "none":
        raise ValueError(f"unsupported compression {compress}")
    ko = append(kernel_blob); ro = append(ramdisk, 0x4000); co = append(command)
    HEADER.pack_into(data, 0, b"YUKXNU01", 1, HEADER.size, len(data), ko, len(kernel_blob),
                     ro, len(ramdisk), co, len(command), 0, 0, 0)
    return bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--ramdisk", type=Path)
    parser.add_argument("--command-line", default="-v keepsyms=1")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--compress", choices=["none", "lz4"], default="none")
    args = parser.parse_args()
    try:
        inputs = [args.kernel] + ([args.ramdisk] if args.ramdisk else [])
        outputs = [args.output] + ([args.report] if args.report else [])
        if len({p.resolve() for p in outputs}) != len(outputs) or any(
                p.resolve() == q.resolve() for p in inputs for q in outputs):
            raise ValueError("outputs must be distinct from each other and inputs")
        kernel = args.kernel.read_bytes()
        ramdisk = args.ramdisk.read_bytes() if args.ramdisk else b""
        payload = pack(kernel, ramdisk, args.command_line, compress=args.compress)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(payload)
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(json.dumps({"format": "YUKXNU01", "version": 1,
                "size": len(payload), "sha256": hashlib.sha256(payload).hexdigest(),
                "kernel_sha256": hashlib.sha256(kernel).hexdigest(), "kernel_compression": args.compress, "kernel_raw_size": len(kernel),
                "ramdisk_sha256": hashlib.sha256(ramdisk).hexdigest(),
                "command_line": args.command_line, "runtime_macho_validation_required": True,
                "device_tested": False}, indent=2) + "\n")
        print(f"XNU payload: {args.output} ({len(payload)} bytes)")
    except (OSError, ValueError, UnicodeError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
