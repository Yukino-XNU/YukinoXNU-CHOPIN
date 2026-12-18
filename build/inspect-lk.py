#!/usr/bin/env python3
"""Inventory a local MTK LK dump and locate candidate AArch64 string references.

Offsets are relative to the extracted LK payload, assuming a 4 KiB-aligned
code base. References are heuristics for manual disassembly, not symbols.
The inventory does not authenticate the vendor image signatures.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

MAGIC = struct.pack("<I", 0x58881688)
NEEDLES = (b"atag,videolfb", b"videolfb -", b"lk finished --> jump to linux")


def images(data):
    records = []
    previous_end = 0
    for match in re.finditer(re.escape(MAGIC), data):
        offset = match.start()
        if offset < previous_end or offset + 512 > len(data):
            continue
        if struct.unpack_from("<I", data, offset + 48)[0] != 0x58891689:
            continue
        size, = struct.unpack_from("<I", data, offset + 4)
        header_size, = struct.unpack_from("<I", data, offset + 52)
        raw_name = data[offset + 8:offset + 40]
        name = raw_name.split(b"\0", 1)[0]
        if (header_size != 512 or not size or size > len(data) - offset - 512 or
                b"\0" not in raw_name or not re.fullmatch(rb"[A-Za-z0-9_.-]+", name)):
            continue
        start = offset + header_size
        records.append({"name": name.decode("ascii"), "header_offset": offset,
                        "payload_offset": start, "size": size,
                        "sha256": hashlib.sha256(data[start:start + size]).hexdigest()})
        previous_end = start + size
    if not records or records[0]["header_offset"] != 0:
        raise ValueError("no supported MTK image header at the start of the dump")
    return records


def references(payload):
    targets = {}
    for needle in NEEDLES:
        for match in re.finditer(re.escape(needle), payload):
            offset = match.start()
            end = payload.find(b"\0", offset, min(offset + 256, len(payload)))
            if end != -1:
                targets[offset] = payload[offset:end].decode("ascii", errors="replace")
                start = payload.rfind(b"\0", max(0, offset - 64), offset) + 1
                prefix = payload[start:offset]
                if all(32 <= byte <= 126 or byte in (9, 10, 13) for byte in prefix):
                    targets[start] = payload[start:end].decode("ascii", errors="replace")
    found = []
    for offset in range(0, max(0, len(payload) - 4), 4):
        word, = struct.unpack_from("<I", payload, offset)
        if word & 0x9F000000 != 0x90000000:  # ADRP Xd, page
            continue
        register = word & 31
        immediate = ((word >> 29) & 3) | (((word >> 5) & 0x7FFFF) << 2)
        if immediate & (1 << 20):
            immediate -= 1 << 21
        page = (offset & ~4095) + (immediate << 12)
        for ahead in range(4, min(24, len(payload) - offset - 3), 4):
            add, = struct.unpack_from("<I", payload, offset + ahead)
            if add & 0x7C000000 == 0x14000000:  # Do not cross a direct branch/call.
                break
            if add & 0xFF800000 != 0x91000000 or (add >> 5) & 31 != register:
                continue
            target = page + (((add >> 10) & 4095) << (12 if add & (1 << 22) else 0))
            if target in targets:
                found.append({"adrp_offset": offset, "add_offset": offset + ahead,
                              "string_offset": target, "text": targets[target]})
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--output", type=Path, help="local JSON report")
    parser.add_argument("--extract", type=Path, help="extract only the lk payload to this file")
    args = parser.parse_args()
    try:
        for path in (args.output, args.extract):
            if path and path.resolve() == args.image.resolve():
                raise ValueError("output must not overwrite the input image")
        if args.output and args.extract and args.output.resolve() == args.extract.resolve():
            raise ValueError("report and extracted payload must use different paths")
        data = args.image.read_bytes()
        records = images(data)
        kernels = [record for record in records if record["name"] == "lk"]
        if len(kernels) != 1:
            raise ValueError("expected exactly one lk payload")
        record = kernels[0]
        payload = data[record["payload_offset"]:record["payload_offset"] + record["size"]]
        report = {"partition_sha256": hashlib.sha256(data).hexdigest(),
                  "images": records, "candidate_string_references": references(payload)}
        text = json.dumps(report, indent=2) + "\n"
        if args.output:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(text)
        else:
            print(text, end="")
        if args.extract:
            args.extract.parent.mkdir(parents=True, exist_ok=True)
            args.extract.write_bytes(payload)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
