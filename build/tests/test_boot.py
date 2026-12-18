#!/usr/bin/env python3
import importlib.util
import gzip
from pathlib import Path
import struct
import unittest
import sys

BUILD = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(BUILD))
spec = importlib.util.spec_from_file_location("pack_boot", BUILD / "pack-boot.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class BootImageTest(unittest.TestCase):
    def setUp(self):
        self.header = bytearray(4096)
        self.header[:8] = b"ANDROID!"
        struct.pack_into("<I", self.header, 20, 1584)
        struct.pack_into("<I", self.header, 40, 4)
        struct.pack_into("<I", self.header, 1580, 4096)
        self.header[44:51] = b"test=1\0"
        self.kernel = bytearray(1024)
        self.kernel[56:60] = b"ARM\x64"
        struct.pack_into("<Q", self.kernel, 16, len(self.kernel))

    def test_layout_and_signature(self):
        image = module.pack(self.header, self.kernel, compression="none")
        self.assertEqual(len(image), 8192)
        self.assertEqual(struct.unpack_from("<I", image, 8)[0], 1024)
        self.assertEqual(struct.unpack_from("<I", image, 1580)[0], 0)
        self.assertEqual(image[44:1580], self.header[44:1580])
        self.assertEqual(image[4096:5120], self.kernel)
        self.assertEqual(image[5120:], bytes(3072))

    def test_gzip_for_mtk_decompressor(self):
        image = module.pack(self.header, self.kernel)
        size = struct.unpack_from("<I", image, 8)[0]
        self.assertEqual(image[4096:4100], b"\x1f\x8b\x08\0")
        self.assertEqual(gzip.decompress(image[4096:4096 + size]), self.kernel)
        self.assertEqual(image, module.pack(self.header, self.kernel))

    def test_reject_ramdisk_loss(self):
        struct.pack_into("<I", self.header, 12, 1)
        with self.assertRaises(ValueError):
            module.pack(self.header, self.kernel)

    def test_reject_wrong_header(self):
        for size in (0, 40, 1583):
            with self.assertRaises(ValueError):
                module.pack(self.header[:size], self.kernel)
        struct.pack_into("<I", self.header, 40, 2)
        with self.assertRaises(ValueError):
            module.pack(self.header, self.kernel)

    def test_reject_truncated_kernel(self):
        with self.assertRaises(ValueError):
            module.pack(self.header, self.kernel[:-1])


if __name__ == "__main__":
    unittest.main()
