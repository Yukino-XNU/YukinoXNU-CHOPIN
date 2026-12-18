#!/usr/bin/env python3
"""Decode a stopped lk RAM snapshot; does not access any device or debugger."""
import argparse
import json
from pathlib import Path
import struct

MAGIC = b"YXLKLOG1"
HEADER = struct.Struct("<8sIIIIQ")
CAPACITIES = (4096, 16384)


def decode(data):
    records = []
    at = data.find(MAGIC)
    while at != -1:
        if len(data) - at >= HEADER.size:
            magic, version, header, capacity, length, dropped = HEADER.unpack_from(data, at)
            if version == 1 and header == HEADER.size and capacity in CAPACITIES:
                if length > capacity or len(data) - at - header < capacity:
                    raise ValueError("invalid or truncated lk log snapshot")
                text = data[at + header:at + header + length]
                if any(byte not in (9, 10, 13) and not 32 <= byte <= 126 for byte in text):
                    raise ValueError("lk log contains non-text bytes")
                records.append({"offset": at, "version": version, "capacity": capacity, "length": length,
                                "dropped": dropped, "text": text.decode("ascii")})
        at = data.find(MAGIC, at + 1)
    if len(records) != 1:
        raise ValueError("expected exactly one valid lk log record")
    return records[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("--json", action="store_true", help="include offsets and overflow count")
    args = parser.parse_args()
    try:
        record = decode(args.snapshot.read_bytes())
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    if args.json:
        print(json.dumps(record, indent=2))
    else:
        print(record["text"], end="")
        if record["dropped"]:
            parser._print_message(f"lk log full: {record['dropped']} bytes dropped\n")


if __name__ == "__main__":
    main()
