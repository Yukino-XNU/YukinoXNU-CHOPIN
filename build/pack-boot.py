#!/usr/bin/env python3
"""Pack lk as a v4 kernel payload using a captured stock boot header."""
import argparse
from pathlib import Path
import struct
from boot_image import gzip_payload

PAGE_SIZE = 4096
HEADER_SIZE = 1584


def pack(header, kernel, compression="gzip"):
    if len(header) < HEADER_SIZE or header[:8] != b"ANDROID!":
        raise ValueError("a captured stock Android boot header is required")
    if (struct.unpack_from("<I", header, 40)[0] != 4 or
            struct.unpack_from("<I", header, 20)[0] != HEADER_SIZE):
        raise ValueError("only Android boot header v4 is supported")
    if struct.unpack_from("<I", header, 12)[0]:
        raise ValueError("stock boot has a ramdisk; refusing to silently discard it")
    if (len(kernel) < 64 or len(kernel) >= 1 << 32 or
            kernel[56:60] != b"ARM\x64" or
            struct.unpack_from("<Q", kernel, 16)[0] != len(kernel)):
        raise ValueError("invalid raw lk ARM64 Image")
    result = bytearray(header[:HEADER_SIZE])
    if compression == "gzip": kernel = gzip_payload(kernel)
    elif compression != "none": raise ValueError("unsupported kernel compression")
    struct.pack_into("<I", result, 8, len(kernel))
    # The stock GKI boot signature cannot authenticate a new payload.
    # This experimental image has no GKI signature or AVB footer.
    struct.pack_into("<I", result, 1580, 0)
    result.extend(bytes(PAGE_SIZE - len(result)))
    result.extend(kernel)
    result.extend(bytes((-len(kernel)) % PAGE_SIZE))
    return bytes(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--header", type=Path, required=True)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--compression", choices=("gzip", "none"), default="gzip")
    args = parser.parse_args()
    try:
        if args.output.resolve() in (args.header.resolve(), args.kernel.resolve()):
            raise ValueError("output must not overwrite an input")
        data = pack(args.header.read_bytes(), args.kernel.read_bytes(), args.compression)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(data)
    except (ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
    print(f"Experimental Android v4 image: {args.output} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
