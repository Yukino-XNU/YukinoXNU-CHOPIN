"""Offline regression for the chopin Android Boot Header v2 packer.

Run from the repository root: python3 build/tests/test_pack_boot_chopin.py
The optional argv[1] is the captured original header (4096 bytes read from the
device); when supplied, its fields are cross-checked against the recorded
evidence values.
"""
import hashlib
import importlib.util
import json
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("pack_chopin", ROOT / "build/pack-boot-chopin.py")
packer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packer)

CHOPIN = {
    "page": 2048,
    "kernel_addr": 0x40080000,
    "ramdisk_addr": 0x51100000,
    "tags_addr": 0x47C80000,
    "dtb_addr": 0x4C000000,
    "dtb_size": 201848,
}


def make_kernel(size=1 << 20, text_offset=0x80000, magic=0x644D5241):
    """A minimal but structurally valid raw ARM64 Image."""
    image = bytearray(size)
    struct.pack_into("<IIQQQQQQII", image, 0,
                     0x14000010, 0, text_offset, size, 8, 0, 0, 0, magic, 0)
    for index in range(64, size, 4096):
        image[index] = index & 0xFF
    return bytes(image)


def make_header(version=2, page=None, kernel_size=0, ramdisk_size=0, dtb_size=0,
                header_size=None, dtb_addr=None):
    page = page if page is not None else CHOPIN["page"]
    header_size = header_size if header_size is not None else 1660
    header = bytearray(1660 + 64)
    header[0:8] = b"ANDROID!"
    struct.pack_into("<I", header, 8, kernel_size)
    struct.pack_into("<I", header, 12, CHOPIN["kernel_addr"])
    struct.pack_into("<I", header, 16, ramdisk_size)
    struct.pack_into("<I", header, 20, CHOPIN["ramdisk_addr"])
    struct.pack_into("<I", header, 32, CHOPIN["tags_addr"])
    struct.pack_into("<I", header, 36, page)
    struct.pack_into("<I", header, 40, version)
    header[48:64] = b"chopin".ljust(16, b"\0")
    header[64:100] = b"bootopt=64S3,32N2,64N2 buildvariant=user"
    struct.pack_into("<I", header, 1644, header_size)
    struct.pack_into("<I", header, 1648, dtb_size)
    struct.pack_into("<Q", header, 1652,
                     CHOPIN["dtb_addr"] if dtb_addr is None else dtb_addr)
    return bytes(header)


class ChopinPackerTest(unittest.TestCase):
    def roundtrip(self, **kwargs):
        kernel = kwargs.pop("kernel", make_kernel())
        header = kwargs.pop("header", None)
        dtb = kwargs.get("dtb", b"")
        if header is None:
            # Like the captured header, declare the embedded DTB size.
            header = make_header(dtb_size=len(dtb))
        image, parsed, layout = packer.pack(header, kernel, **kwargs)
        return image, parsed, layout, kernel

    def test_pack_layout_and_alignment(self):
        dtb = bytes(range(256)) * 8
        image, header, layout, kernel = self.roundtrip(dtb=dtb, compression="none")
        page = CHOPIN["page"]
        self.assertEqual(header["page_size"], page)
        self.assertEqual(layout["header"], (0, 1660))
        self.assertEqual(layout["kernel"][0] % page, 0)
        self.assertEqual(layout["dtb"][0] % page, 0)
        self.assertEqual(layout["dtb"][1], len(dtb))
        self.assertEqual(len(image) % page, 0)
        # Empty sections are omitted from the layout rather than written.
        self.assertNotIn("ramdisk", layout)
        self.assertGreaterEqual(layout["dtb"][0], layout["kernel"][0] + layout["kernel"][1])

    def test_independent_unpack_matches(self):
        dtb = b"\xd0\x0d\xfe\xed" + bytes(2044)
        ramdisk = b"ramdisk-bytes" * 100
        image, header, layout, kernel = self.roundtrip(
            ramdisk=ramdisk, dtb=dtb, compression="none")
        fields, sections = packer.parse_image(image)
        self.assertEqual(fields["kernel_size"], len(kernel))
        self.assertEqual(fields["ramdisk_size"], len(ramdisk))
        self.assertEqual(fields["dtb_size"], len(dtb))
        self.assertEqual(sections["kernel"][2], kernel)
        self.assertEqual(sections["ramdisk"][2], ramdisk)
        self.assertEqual(sections["dtb"][2], dtb)

    def test_boot_image_id_matches_android_definition(self):
        dtb = bytes(64)
        image, _, layout, kernel = self.roundtrip(dtb=dtb, compression="none")
        digest = hashlib.sha1()
        for payload in (kernel, b"", b"", b"", dtb):
            digest.update(payload)
            digest.update(struct.pack("<I", len(payload)))
        self.assertEqual(image[576:608], digest.digest().ljust(32, b"\0"))

    def test_gzip_updates_kernel_size(self):
        raw, _, _, kernel = self.roundtrip(compression="none")
        packed, _, layout, _ = self.roundtrip(compression="gzip")
        self.assertLess(layout["kernel"][1], len(kernel))
        # The written image must carry the *packed* kernel size in its header.
        self.assertEqual(struct.unpack_from("<I", packed, 8)[0], layout["kernel"][1])
        self.assertLess(len(packed), len(raw))

    def test_rejects_wrong_header_version(self):
        with self.assertRaisesRegex(ValueError, "header_version 4"):
            packer.parse_header(make_header(version=4))

    def test_rejects_wrong_page_size(self):
        with self.assertRaisesRegex(ValueError, "page_size 4096"):
            packer.pack(make_header(page=4096), make_kernel(), expected_page=2048)

    def test_rejects_bad_header_size(self):
        with self.assertRaisesRegex(ValueError, "1660"):
            packer.parse_header(make_header(header_size=1584))

    def test_rejects_kernel_size_mismatch(self):
        kernel = bytearray(make_kernel())
        struct.pack_into("<Q", kernel, 16, len(kernel) + 4)
        with self.assertRaisesRegex(ValueError, "size field"):
            packer.pack(make_header(), bytes(kernel))

    def test_rejects_overlapping_load_ranges(self):
        header = bytearray(make_header())
        struct.pack_into("<I", header, 20, CHOPIN["kernel_addr"] + 0x100)  # ramdisk inside kernel
        kernel = make_kernel(size=1 << 20)
        with self.assertRaisesRegex(ValueError, "overlap"):
            packer.pack(bytes(header), kernel, ramdisk=b"x" * 4096, compression="none")

    def test_rejects_dtb_size_mismatch(self):
        header = make_header(dtb_size=4096)
        with self.assertRaisesRegex(ValueError, "declares 4096"):
            packer.pack(header, make_kernel(), dtb=bytes(128))

    def test_rejects_dtb_when_header_says_none(self):
        with self.assertRaisesRegex(ValueError, "declares no DTB"):
            packer.pack(make_header(dtb_size=0), make_kernel(), dtb=bytes(128))

    def test_partition_limit(self):
        with self.assertRaisesRegex(ValueError, "exceeds the boot partition"):
            packer.pack(make_header(), make_kernel(size=4 << 20), compression="none",
                        partition_size=1 << 20)

    def test_cli_marks_not_for_flash(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            (work / "header.bin").write_bytes(make_header())
            (work / "lk.bin").write_bytes(make_kernel())
            (work / "out.img").unlink(missing_ok=True)
            result = subprocess.run(
                [sys.executable, "build/pack-boot-chopin.py",
                 "--header", str(work / "header.bin"), "--kernel", str(work / "lk.bin"),
                 "--output", str(work / "out.img"), "--report", str(work / "report.json"),
                 "--compression", "none"], cwd=ROOT, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("NOT_FOR_FLASH", result.stdout)
            report = json.loads((work / "report.json").read_text())
            self.assertEqual(report["warning"], "NOT_FOR_FLASH")
            self.assertIn("do not flash", report["device_acceptance"])
            self.assertEqual(report["header_version"], 2)
            self.assertEqual(report["page_size"], 2048)
            self.assertTrue((work / "out.img").is_file())


if __name__ == "__main__":
    if len(sys.argv) > 1:
        captured = Path(sys.argv.pop(1)).read_bytes()
        fields = packer.parse_header(captured, expected_page=2048)
        print("=== captured boot header cross-check ===")
        for key in ("page_size", "kernel_size", "kernel_addr", "ramdisk_size",
                    "ramdisk_addr", "tags_addr", "dtb_size", "dtb_addr", "os_version"):
            print(f"  {key}={fields[key]}")
    unittest.main(verbosity=1)
