#!/usr/bin/env python3
"""Build a self-contained diagnostic boot v2 with the captured vendor DTB.

This preserves the DT table bytes and load addresses from vendor_boot; a live
FDT, when supplied, is used for compatibility checks, never embedded as-is.
No signatures are forged, and bootloader acceptance requires user testing.
"""
import argparse
import hashlib
import json
from pathlib import Path
from boot_image import pack_v2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--header", type=Path, required=True)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--vendor-boot", type=Path, required=True)
    parser.add_argument("--live-fdt", type=Path)
    parser.add_argument("--ramdisk", type=Path, help="optional lk payload; defaults to an empty gzip cpio")
    parser.add_argument("--compression", choices=("gzip", "none"), default="gzip")
    parser.add_argument("--partition-size", type=int, help="captured device boot partition size in bytes")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    try:
        inputs = (args.header, args.kernel, args.vendor_boot, args.live_fdt, args.ramdisk)
        outputs = (args.output, args.report)
        if any(out.resolve() == source.resolve() for out in outputs if out for source in inputs if source):
            raise ValueError("output must not overwrite an input")
        if args.report and args.report.resolve() == args.output.resolve():
            raise ValueError("image and report need different paths")
        data = {"header": args.header.read_bytes(), "kernel": args.kernel.read_bytes(),
                "vendor": args.vendor_boot.read_bytes()}
        live = args.live_fdt.read_bytes() if args.live_fdt else None
        image, source = pack_v2(**data, live_fdt=live,
                                ramdisk=args.ramdisk.read_bytes() if args.ramdisk else None,
                                compression=args.compression, partition_size=args.partition_size)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(image)
        report = {"header_version": 2, "size": len(image), "sha256": hashlib.sha256(image).hexdigest(),
                  "inputs": {key: hashlib.sha256(value).hexdigest() for key, value in data.items()},
                  "vendor_layout": source, "live_fdt_sha256": hashlib.sha256(live).hexdigest() if live else None,
                  "ramdisk": "provided" if args.ramdisk else "empty-gzip-cpio",
                  "kernel_compression": args.compression,
                  "partition_size": args.partition_size,
                  "avb_signature": False, "device_acceptance": "not tested"}
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(json.dumps(report, indent=2) + "\n")
        print(f"Experimental standalone v2 image: {args.output} ({len(image)} bytes)")
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
