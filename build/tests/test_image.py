import importlib.util
from pathlib import Path
import struct
import unittest

spec = importlib.util.spec_from_file_location("image", Path(__file__).parents[1] / "check-image.py")
image = importlib.util.module_from_spec(spec)
spec.loader.exec_module(image)


def elf(kind=275, debug_kind=257, dynamic=False, evidence=True):
    data = bytearray(512)
    struct.pack_into("<16sHHIQQQIHHHHHH", data, 0, b"\x7fELF\x02\x01" + bytes(10),
                     2, 183, 1, 0, 0, 64, 0, 64, 0, 0, 64, 5, 0)
    # Empty section, live text, debug info, live relocation, debug relocation.
    for i, values in enumerate(((0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
                               (0, 1, 6, 0, 400, 4, 0, 0, 4, 0),
                               (0, 1, 0, 0, 404, 4, 0, 0, 1, 0),
                               (0, 4, 2 if dynamic else 0, 0, 416, 24 if evidence else 0, 0, 1, 8, 24),
                               (0, 4, 0, 0, 440, 24, 0, 2, 8, 24))):
        struct.pack_into("<IIQQQQIIQQ", data, 64 + i * 64, *values)
    struct.pack_into("<QQq", data, 416, 0x20, kind, 0)
    struct.pack_into("<QQq", data, 440, 0x40, debug_kind, 0)
    return data


class ImageRelocationTest(unittest.TestCase):
    def test_pc_relative_and_debug_absolute(self):
        self.assertEqual(image.validate_relocations(elf()), 1)

    def test_absolute_pointers_movw_and_runtime_relocations(self):
        for kind in (257, 258, 259, 263, 1027):
            with self.assertRaises(ValueError): image.validate_relocations(elf(kind=kind))
        with self.assertRaises(ValueError): image.validate_relocations(elf(dynamic=True))

    def test_missing_or_truncated_evidence(self):
        for data in (b"", elf()[:80], elf(evidence=False)):
            with self.assertRaises(ValueError): image.validate_relocations(data)


if __name__ == "__main__":
    unittest.main()
