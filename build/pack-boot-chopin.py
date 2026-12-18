#!/usr/bin/env python3
"""Pack an experimental Android Boot Header v2 image for the chopin handset.

NOT_FOR_FLASH: this tool produces offline test images only.  It never touches a
device, never signs anything, and never modifies vbmeta/AVB structures.

Why a separate tool: the official pack-boot.py requires a v4 header, 4096-byte
pages and a ramdisk-less stock boot, and pack-boot-v2.py takes its page size,
load addresses and DT table from a valid vendor_boot.  The chopin handset uses a
v2 header with 2048-byte pages and an embedded DTB, and its vendor_boot_b
partition is entirely zero, so neither official path applies.  This tool derives
every parameter from the captured original boot header instead.

Layout produced (Android boot image v2):
    [ 1660-byte header ][ pad to page ]
    [ kernel            ][ pad to page ]
    [ ramdisk           ][ pad to page ]
    [ second            ][ pad to page ]   (empty by default)
    [ recovery_dtbo     ][ pad to page ]   (empty by default)
    [ dtb               ][ pad to page ]
Physical load ranges (kernel_addr / ramdisk_addr / dtb_addr) are checked for
overlap before anything is written.
"""
import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

V2_HEADER_SIZE = 1660


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def align(value, page):
    return (value + page - 1) // page * page


def read_u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def read_u64(data, offset):
    return struct.unpack_from("<Q", data, offset)[0]


def parse_header(data, expected_page=None):
    """Validate a captured Android boot header and return its v2 fields."""
    if len(data) < V2_HEADER_SIZE:
        raise ValueError("header shorter than the v2 header size (1660 bytes)")
    if data[:8] != b"ANDROID!":
        raise ValueError("header does not start with ANDROID!")
    version = read_u32(data, 40)
    if version != 2:
        raise ValueError(f"unsupported header_version {version}; this tool packs v2 only")
    page = read_u32(data, 36)
    if page < 512 or page > 65536 or page & (page - 1):
        raise ValueError(f"invalid page_size {page}")
    if expected_page is not None and page != expected_page:
        raise ValueError(f"page_size {page} does not match the expected {expected_page}")
    header_size = read_u32(data, 1644)
    if header_size != V2_HEADER_SIZE:
        raise ValueError(f"v2 header_size must be {V2_HEADER_SIZE}, got {header_size}")
    fields = {
        "page_size": page,
        "kernel_size": read_u32(data, 8),
        "kernel_addr": read_u32(data, 12),
        "ramdisk_size": read_u32(data, 16),
        "ramdisk_addr": read_u32(data, 20),
        "second_size": read_u32(data, 24),
        "second_addr": read_u32(data, 28),
        "tags_addr": read_u32(data, 32),
        "header_version": version,
        "os_version": read_u32(data, 44),
        "recovery_dtbo_size": read_u32(data, 1632),
        "recovery_dtbo_offset": read_u64(data, 1636),
        "dtb_size": read_u32(data, 1648),
        "dtb_addr": read_u64(data, 1652),
    }
    for name in ("kernel_addr", "ramdisk_addr", "tags_addr"):
        if not fields[name]:
            raise ValueError(f"{name} is zero; refusing to build a v2 image from it")
    return fields


def image_id(kernel, ramdisk, second, recovery_dtbo, dtb):
    digest = hashlib.sha1()
    for payload in (kernel, ramdisk, second, recovery_dtbo, dtb):
        digest.update(payload)
        digest.update(struct.pack("<I", len(payload)))
    return digest.digest()


def check_load_ranges(header, kernel, ramdisk, second, dtb):
    ranges = []
    for name, base, size in (("kernel", header["kernel_addr"], len(kernel)),
                             ("ramdisk", header["ramdisk_addr"], len(ramdisk)),
                             ("second", header["second_addr"], len(second)),
                             ("dtb", header["dtb_addr"], len(dtb))):
        if not size:
            continue
        if not base or size > (1 << 64) - 1 - base:
            raise ValueError(f"{name} load range is invalid")
        ranges.append((name, base, base + size))
    for index, (name_a, lo_a, hi_a) in enumerate(ranges):
        for name_b, lo_b, hi_b in ranges[index + 1:]:
            if lo_a < hi_b and lo_b < hi_a:
                raise ValueError(f"{name_a} and {name_b} load ranges overlap")


def gzip_payload(data):
    import gzip
    return gzip.compress(data, mtime=0)


def pack(header_bytes, kernel, ramdisk=b"", dtb=b"", compression="gzip",
         expected_page=2048, partition_size=None, second=b"", recovery_dtbo=b""):
    header = parse_header(header_bytes, expected_page)
    if read_u32(header_bytes, 8) < len(kernel) and compression == "none":
        pass  # packed kernel size is authoritative; source size is checked below
    if len(kernel) < 64 or kernel[56:60] != b"ARM\x64":
        raise ValueError("kernel is not a raw ARM64 Image")
    if read_u64(kernel, 16) != len(kernel):
        raise ValueError("kernel ARM64 Image size field does not match the file length")
    if compression == "gzip":
        packed_kernel = gzip_payload(kernel)
    elif compression == "none":
        packed_kernel = kernel
    else:
        raise ValueError(f"unsupported compression {compression}")
    if header["dtb_size"] and dtb and len(dtb) != header["dtb_size"]:
        raise ValueError(f"dtb is {len(dtb)} bytes but the header declares {header['dtb_size']}")
    if not header["dtb_size"] and dtb:
        raise ValueError("header declares no DTB but a DTB was supplied")
    check_load_ranges(header, packed_kernel, ramdisk, second, dtb)

    page = header["page_size"]
    out = bytearray(header_bytes[:V2_HEADER_SIZE])
    struct.pack_into("<I", out, 8, len(packed_kernel))
    struct.pack_into("<I", out, 16, len(ramdisk))
    struct.pack_into("<I", out, 24, len(second))
    struct.pack_into("<I", out, 1632, len(recovery_dtbo))
    struct.pack_into("<I", out, 1648, len(dtb))
    struct.pack_into("<I", out, 1644, V2_HEADER_SIZE)
    # Recompute the Android boot image ID from the payloads actually written.
    digest = image_id(packed_kernel, ramdisk, second, recovery_dtbo, dtb)
    out[576:608] = digest.ljust(32, b"\0")
    layout = {"header": (0, V2_HEADER_SIZE)}
    cursor = align(V2_HEADER_SIZE, page)
    for name, payload in (("kernel", packed_kernel), ("ramdisk", ramdisk),
                          ("second", second), ("recovery_dtbo", recovery_dtbo),
                          ("dtb", dtb)):
        if not payload:
            continue
        out.extend(bytes(cursor - len(out)))
        out.extend(payload)
        layout[name] = (cursor, len(payload))
        cursor = align(len(out), page)
    out.extend(bytes(align(len(out), page) - len(out)))
    if partition_size is not None and len(out) > partition_size:
        raise ValueError(f"image ({len(out)} B) exceeds the boot partition ({partition_size} B)")
    return bytes(out), header, layout


def parse_image(image):
    """Independent re-read of a packed v2 image (used by the tests)."""
    fields = parse_header(image[:V2_HEADER_SIZE])
    page = fields["page_size"]
    cursor = align(V2_HEADER_SIZE, page)
    sections = {}
    for name, size_key in (("kernel", "kernel_size"), ("ramdisk", "ramdisk_size"),
                           ("second", "second_size"),
                           ("recovery_dtbo", "recovery_dtbo_size"), ("dtb", "dtb_size")):
        size = fields[size_key]
        if not size:
            sections[name] = (cursor, 0, b"")
            continue
        sections[name] = (cursor, size, image[cursor:cursor + size])
        cursor = align(cursor + size, page)
    return fields, sections


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--header", type=Path, required=True,
                        help="captured original v2 boot header (>=1660 bytes)")
    parser.add_argument("--kernel", type=Path, required=True, help="raw ARM64 Image (lk.bin)")
    parser.add_argument("--ramdisk", type=Path)
    parser.add_argument("--dtb", type=Path, help="DTB bytes to embed after the ramdisk")
    parser.add_argument("--second", type=Path)
    parser.add_argument("--recovery-dtbo", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--compression", choices=("gzip", "none"), default="gzip")
    parser.add_argument("--page-size", type=int, default=2048)
    parser.add_argument("--partition-size", type=int)
    args = parser.parse_args()
    try:
        inputs = [path for path in (args.header, args.kernel, args.ramdisk, args.dtb,
                                    args.second, args.recovery_dtbo) if path]
        for path in (args.output, args.report):
            if path and any(path.resolve() == source.resolve() for source in inputs):
                raise ValueError("output must not overwrite an input")
        header_bytes = args.header.read_bytes()
        kernel = args.kernel.read_bytes()
        image, header, layout = pack(
            header_bytes, kernel,
            ramdisk=args.ramdisk.read_bytes() if args.ramdisk else b"",
            dtb=args.dtb.read_bytes() if args.dtb else b"",
            compression=args.compression, expected_page=args.page_size,
            partition_size=args.partition_size,
            second=args.second.read_bytes() if args.second else b"",
            recovery_dtbo=args.recovery_dtbo.read_bytes() if args.recovery_dtbo else b"")
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(image)
        report = {
            "warning": "NOT_FOR_FLASH",
            "reason": "experimental offline image; AVB/vbmeta are untouched and no signature is produced",
            "header_version": header["header_version"],
            "page_size": header["page_size"],
            "size": len(image),
            "sha256": sha256(image),
            "layout": {name: {"offset": offset, "bytes": size}
                       for name, (offset, size) in layout.items()},
            "load_addresses": {"kernel": hex(header["kernel_addr"]),
                               "ramdisk": hex(header["ramdisk_addr"]),
                               "tags": hex(header["tags_addr"]),
                               "dtb": hex(header["dtb_addr"])},
            "inputs": {name: sha256(data) for name, data in (
                ("header", header_bytes), ("kernel", kernel))},
            "compression": args.compression,
            "device_acceptance": "not tested; do not flash",
        }
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(json.dumps(report, indent=2) + "\n")
        print(f"NOT_FOR_FLASH experimental chopin v2 image: {args.output} ({len(image)} bytes)")
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
