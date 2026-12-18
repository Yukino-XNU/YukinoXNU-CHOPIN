"""Verify redundant YXS1 debug frames from an unmodified pstore capture."""
import itertools
from collections import Counter
import re
import zlib

HEADER = re.compile(rb"YXS1 ([0-4]) ([0-9a-f]{8}) ([0-9a-f]{8})\n")
MAX_SIZE = 16384


def decode(data):
    if len(data) > 1024 * 1024:
        raise ValueError("pstore capture exceeds 1 MiB")
    groups = {}
    for match in HEADER.finditer(data):
        length, crc = (int(value, 16) for value in match.group(2, 3))
        if length <= MAX_SIZE:
            groups.setdefault((length, crc), []).append((int(match.group(1)), match.start()))
    verified = {}

    def accept(encoded, length, crc, recovered):
        try:
            raw = bytes.fromhex(encoded.decode("ascii"))
        except (ValueError, UnicodeDecodeError):
            return
        if len(raw) != length or zlib.crc32(raw) != crc:
            return
        if any(byte not in (9, 10, 13) and not 32 <= byte <= 126 for byte in raw):
            return
        # Never publish a reconstruction unless the whole prefix passes CRC32.
        verified[raw] = verified.get(raw, True) and recovered

    def symbol_votes(votes, length, crc):
        # A bit majority can lose when three copies share one damaged bit.
        # Consider only hex symbols actually present in at least two of all
        # five physical copies. Bound the search; CRC does not invent symbols.
        if len(votes) != 5:
            return
        encoded = bytearray()
        alternatives = []
        for at, column in enumerate(zip(*votes)):
            counts = Counter(byte for byte in column if byte in b"0123456789abcdef")
            choices = sorted(byte for byte, count in counts.items() if count >= 2)
            if not choices:
                return
            encoded.append(choices[0])
            if len(choices) > 1:
                alternatives.append((at, choices))
                if len(alternatives) > 16:  # At most 65536 whole-prefix candidates.
                    return
        for choice in itertools.product(*(values for _, values in alternatives)):
            for (at, _), value in zip(alternatives, choice):
                encoded[at] = value
            accept(encoded, length, crc, True)

    def payload_at(at, length):
        encoded_size = length * 2 + (length + 31) // 32
        if at + 25 + encoded_size > len(data):
            return None
        payload = bytearray()
        pos = at + 25
        while len(payload) < length * 2:
            take = min(64, length * 2 - len(payload))
            payload.extend(data[pos:pos + take])
            pos += take + 1
        return bytes(payload)

    for (length, crc), frames in groups.items():
        # Any intact CRC-verified copy is sufficient, even in a partial capture.
        for _, at in frames:
            encoded = payload_at(at, length)
            if encoded is not None:
                accept(encoded, length, crc, False)
        encoded_size = length * 2 + (length + 31) // 32
        stride = 25 + encoded_size + 5  # Fixed header, payload columns, YXE1.
        origins = Counter(at - copy * stride for copy, at in frames)
        best = max(origins.values())
        for origin, support in origins.items():
            if origin < 0 or support != best:
                continue
            votes = []
            for copy in range(5):
                at = origin + copy * stride
                expected = f"YXS1 {copy} {length:08x} {crc:08x}\n".encode()
                actual = data[at:at + 25]
                end = at + 25 + encoded_size
                if len(actual) != 25 or end + 5 > len(data):
                    continue
                # Locate a damaged header only on the exact grid established
                # by intact headers. Do not count the same physical copy twice.
                distance = sum(bin(a ^ b).count("1") for a, b in zip(actual, expected))
                footer = data[end:end + 5]
                if distance > 8 or sum(bin(a ^ b).count("1") for a, b in zip(footer, b"YXE1\n")) > 2:
                    continue
                encoded = payload_at(at, length)
                accept(encoded, length, crc, distance != 0)
                votes.append(encoded)
            for size in (5, 3):
                for subset in itertools.combinations(votes, size):
                    majority = bytes(sum((sum((byte >> bit) & 1 for byte in column) > size // 2) << bit
                                         for bit in range(8)) for column in zip(*subset))
                    accept(majority, length, crc, True)
            symbol_votes(votes, length, crc)
    if len(verified) != 1:
        raise ValueError("no unique CRC-verified debug snapshot; retain the raw capture")
    raw, recovered = next(iter(verified.items()))
    return {"integrity": "crc32-verified", "recovered": recovered,
            "length": len(raw), "crc32": f"{zlib.crc32(raw):08x}", "text": raw.decode("ascii")}
