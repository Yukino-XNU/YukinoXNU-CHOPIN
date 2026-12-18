#!/usr/bin/env python3
import importlib.util
from pathlib import Path
import struct
import unittest

path = Path(__file__).resolve().parent.parent / "inspect-lk.py"
spec = importlib.util.spec_from_file_location("inspect_lk", path)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


def container(payload):
    header = bytearray(512)
    header[:4] = module.MAGIC
    struct.pack_into("<I", header, 4, len(payload))
    header[8:11] = b"lk\0"
    struct.pack_into("<II", header, 48, 0x58891689, 512)
    return bytes(header) + payload


class InspectLkTest(unittest.TestCase):
    def test_bounds(self):
        data = container(b"example")
        record, = module.images(data)
        self.assertEqual(record["payload_offset"], 512)
        self.assertEqual(record["size"], 7)
        for damaged in (data[:-1], data[:64], b"unrelated"):
            with self.assertRaises(ValueError):
                module.images(damaged)

    def test_positive_and_negative_adrp(self):
        for source, target in ((0, 0x1010), (0x2000, 0x10)):
            payload = bytearray(0x2020)
            text = b"atag,videolfb\0"
            payload[target:target + len(text)] = text
            pages = (target >> 12) - (source >> 12)
            immediate = pages & 0x1FFFFF
            adrp = 0x90000000 | ((immediate & 3) << 29) | ((immediate >> 2) << 5) | 2
            add = 0x91000000 | ((target & 4095) << 10) | (2 << 5) | 0
            struct.pack_into("<II", payload, source, adrp, add)
            record, = module.references(payload)
            self.assertEqual(record["string_offset"], target)
            self.assertEqual(record["adrp_offset"], source)

    def test_no_reference_across_call(self):
        payload = bytearray(256)
        payload[128:141] = b"atag,videolfb\0"
        struct.pack_into("<III", payload, 0, 0x90000002, 0x94000000,
                         0x91000000 | (128 << 10) | (2 << 5))
        self.assertEqual(module.references(payload), [])

    def test_log_prefix(self):
        payload = bytearray(256)
        message = b"%s:%d: lk finished --> jump to linux kernel %s\0"
        payload[128:128 + len(message)] = message
        struct.pack_into("<II", payload, 0, 0x90000002,
                         0x91000000 | (128 << 10) | (2 << 5))
        record, = module.references(payload)
        self.assertEqual(record["string_offset"], 128)
        self.assertTrue(record["text"].startswith("%s:%d:"))


if __name__ == "__main__":
    unittest.main()
