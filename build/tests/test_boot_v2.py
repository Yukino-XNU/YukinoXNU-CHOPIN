import gzip
import hashlib
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import boot_image as boot


def fdt(compatible=b"mediatek,MT6985\0"):
    tree = struct.pack(">I", 1) + bytes(4)
    tree += struct.pack(">III", 3, len(compatible), 0) + compatible
    tree += bytes((-len(tree)) % 4) + struct.pack(">II", 2, 9)
    names = b"compatible\0"
    header = struct.pack(">10I", 0xd00dfeed, 56 + len(tree) + len(names),
                         56, 56 + len(tree), 40, 17, 16, 0, len(names), len(tree))
    return header + bytes(16) + tree + names


class BootV2Test(unittest.TestCase):
    def setUp(self):
        self.dtb = fdt()
        table = struct.pack(">8I", 0xd7b7ab1e, 64 + len(self.dtb), 32, 32, 1, 32, 2048, 0)
        table += struct.pack(">8I", len(self.dtb), 64, 123, 2, 4, 5, 6, 7) + self.dtb
        self.vendor = bytearray(8192 + len(table))
        self.vendor[:8] = b"VNDRBOOT"
        struct.pack_into("<5I", self.vendor, 8, 4, 4096, 0x40000000, 0x66f00000, 1)
        self.vendor[28:35] = b"board=1"
        struct.pack_into("<I", self.vendor, 2076, 0x47c80000)
        struct.pack_into("<IIQ", self.vendor, 2096, 2128, len(table), 0x47c80000)
        self.vendor[8192:] = table
        self.header = bytearray(4096); self.header[:8] = b"ANDROID!"
        struct.pack_into("<I", self.header, 8, 4096)
        struct.pack_into("<I", self.header, 20, 1584)
        struct.pack_into("<I", self.header, 40, 4)
        self.header[44:49] = b"log=1"
        self.kernel = bytearray(4096)
        struct.pack_into("<IIQQQQQQII", self.kernel, 0, 0x14000010, 0,
                         0x80000, len(self.kernel), 8, 0, 0, 0, 0x644d5241, 0)

    def pack(self, **kwargs):
        return boot.pack_v2(self.header, self.kernel, self.vendor, **kwargs)

    def test_complete_layout_and_id(self):
        data, metadata = self.pack(live_fdt=self.dtb)
        fields = struct.unpack_from("<10I", data, 8)
        self.assertEqual(fields[1:4], (0x40000000, len(boot.empty_ramdisk()), 0x66f00000))
        self.assertEqual(fields[6:9], (0x47c80000, 4096, 2))
        self.assertEqual(gzip.decompress(data[4096:4096 + fields[0]]), self.kernel)
        rd = data[8192:8192 + fields[2]]
        tree = data[12288:12288 + metadata["dtb_size"]]
        self.assertEqual(tree, self.vendor[8192:])
        self.assertEqual(data[64:80].split(b"\0")[0], b"log=1 board=1")
        digest = hashlib.sha1()
        for part in (data[4096:4096 + fields[0]], rd, b"", b"", tree):
            digest.update(part); digest.update(struct.pack("<I", len(part)))
        self.assertEqual(data[576:596], digest.digest())
        self.assertEqual(struct.unpack_from("<I", data, 1644)[0], 1660)
        self.assertEqual(struct.unpack_from("<IQ", data, 1648), (len(tree), 0x47c80000))
        self.assertEqual(metadata["dtb"]["entries"][0]["custom"], [4, 5, 6, 7])

    def test_ramdisk_is_deterministic_cpio(self):
        a = boot.empty_ramdisk()
        self.assertEqual(a, boot.empty_ramdisk())
        cpio = gzip.decompress(a)
        self.assertEqual(cpio[:6], b"070701")
        self.assertEqual(cpio[110:].rstrip(b"\0"), b"TRAILER!!!")

    def test_live_compatible_mismatch(self):
        with self.assertRaises(ValueError): self.pack(live_fdt=fdt(b"other,soc\0"))

    def test_reject_init_boot_header(self):
        struct.pack_into("<II", self.header, 8, 0, 128)
        with self.assertRaises(ValueError): self.pack()

    def test_truncated_and_invalid_dt_table(self):
        for end in (0, 2111, 8192, len(self.vendor) - 1):
            with self.assertRaises(ValueError): boot.vendor_info(self.vendor[:end])
        struct.pack_into(">I", self.vendor, 8192 + 36, 32)  # overlaps entry header
        with self.assertRaises(ValueError): self.pack()

    def test_overlap_and_alignment(self):
        struct.pack_into("<I", self.vendor, 20, 0x40000000)
        with self.assertRaises(ValueError): self.pack()
        struct.pack_into("<I", self.vendor, 20, 0x66f00000)
        struct.pack_into("<I", self.vendor, 16, 0x40000001)
        with self.assertRaises(ValueError): self.pack()

    def test_empty_ramdisk_and_bad_entry(self):
        with self.assertRaises(ValueError): self.pack(ramdisk=b"")
        struct.pack_into("<I", self.kernel, 0, 0x14000000)
        with self.assertRaises(ValueError): self.pack()

    def test_invalid_fdt(self):
        for data in (self.dtb[:-1], self.dtb[:40], bytes(40)):
            with self.assertRaises(ValueError): boot.fdt_info(data)

    def test_partition_size_includes_ramdisk_and_dtb(self):
        data, _ = self.pack(ramdisk=bytes(16384))
        self.assertEqual(self.pack(ramdisk=bytes(16384), partition_size=len(data))[0], data)
        for limit in (-1, 0, len(data) - 1):
            with self.assertRaises(ValueError): self.pack(ramdisk=bytes(16384), partition_size=limit)


if __name__ == "__main__":
    unittest.main()
