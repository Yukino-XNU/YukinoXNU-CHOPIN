import importlib.util
import itertools
from pathlib import Path
import unittest
import zlib

spec = importlib.util.spec_from_file_location("pstore_log", Path(__file__).parents[1] / "pstore_log.py")
log = importlib.util.module_from_spec(spec)
spec.loader.exec_module(log)


def frame(raw, copy):
    header = f"YXS1 {copy} {len(raw):08x} {zlib.crc32(raw):08x}\n".encode()
    return header + b"".join(raw[at:at + 32].hex().encode() + b"\n" for at in range(0, len(raw), 32)) + b"YXE1\n"


class PstoreLogTest(unittest.TestCase):
    raw = b"YukinoXNU Booted\n" + b"YukinoXNU: debug display.DSI0=0x000000001400d000\n" * 8

    def test_crc_vector_and_intact(self):
        result = log.decode(b"plain console\n" + frame(b"123456789", 0))
        self.assertEqual(result["crc32"], "cbf43926")
        self.assertFalse(result["recovered"])
        self.assertEqual(log.decode(frame(b"123456789", 4))["text"], "123456789")

    def test_all_five_copies_damaged_but_majority_verified(self):
        copies = []
        for copy in range(5):
            data = bytearray(frame(self.raw, copy))
            data[25 + copy * 5] ^= 1
            copies.append(bytes(data))
        result = log.decode(b"".join(copies))
        self.assertEqual(result["text"].encode(), self.raw)
        self.assertTrue(result["recovered"])

    def test_damaged_header_and_line_separator(self):
        copies = [bytearray(frame(self.raw, copy)) for copy in range(5)]
        copies[0][0] ^= 1
        copies[1][25 + 64] ^= 8
        result = log.decode(b"".join(bytes(copy) for copy in copies))
        self.assertEqual(result["text"].encode(), self.raw)

    def test_corrupt_magic_and_crc_header_still_uses_all_five_copies(self):
        copies = []
        for copy in range(5):
            data = bytearray(frame(self.raw, copy))
            data[25 + copy * 5] ^= 1
            if copy == 2:
                data[2] ^= 2; data[19] ^= 0x40
            copies.append(bytes(data))
        result = log.decode(b"".join(copies))
        self.assertEqual(result["text"].encode(), self.raw)
        self.assertTrue(result["recovered"])

    def test_unrecoverable_is_not_published(self):
        copies = []
        for copy in range(5):
            data = bytearray(frame(self.raw, copy))
            data[25 + copy * 5 + 12] ^= 1
            data[25] ^= 1
            copies.append(bytes(data))
        with self.assertRaises(ValueError):
            log.decode(b"".join(copies))

    def test_shared_bit_damage_can_defeat_every_majority(self):
        raw = b"11111111111111111111\n"
        copies = [bytearray(frame(raw, copy)) for copy in range(5)]
        for at, damaged in enumerate(itertools.combinations(range(5), 3)):
            for copy in damaged:
                copies[copy][25 + at * 2 + 1] = ord("9")
        result = log.decode(b"".join(copies))
        self.assertEqual(result["text"].encode(), raw)
        self.assertTrue(result["recovered"])

    def test_symbol_search_has_a_fixed_budget(self):
        raw = b"1" * 20
        copies = [bytearray(frame(raw, copy)) for copy in range(5)]
        triples = list(itertools.combinations(range(5), 3))
        for at in range(17):
            for copy in triples[at % len(triples)]:
                copies[copy][25 + at * 2 + 1] = ord("9")
        with self.assertRaises(ValueError):
            log.decode(b"".join(copies))

    def test_ambiguous_or_plain_old_log(self):
        for data in (self.raw, frame(b"one\n", 0) + frame(b"two\n", 1), frame(self.raw, 0)[:30]):
            with self.assertRaises(ValueError): log.decode(data)

    def test_invalid_lengths_and_control_characters(self):
        for data in (b"YXS1 0 ffffffff 00000000\n", frame(b"\x00", 0)):
            with self.assertRaises(ValueError): log.decode(data)


if __name__ == "__main__":
    unittest.main()
