#!/usr/bin/env python3
import importlib.util
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("pack_xnu", ROOT / "build/pack-xnu.py")
pack_xnu = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pack_xnu)


def kernel():
    data = bytearray(512)
    struct.pack_into("<8I", data, 0, 0xfeedfacf, 0x0100000c, 0, 2, 2, 360, 0, 0)
    va = 0xfffffff000000000
    struct.pack_into("<II16sQQQQIIII", data, 32, 0x19, 72, b"__TEXT", va, 16384, 0, len(data), 5, 5, 0, 0)
    struct.pack_into("<4I", data, 104, 5, 288, 6, 68)
    struct.pack_into("<Q", data, 376, va + 400)
    return bytes(data)


class PayloadTests(unittest.TestCase):
    def test_raw_kernel_and_arguments(self):
        data = pack_xnu.pack(kernel())
        fields = pack_xnu.HEADER.unpack_from(data)
        self.assertEqual(fields[:4], (b"YUKXNU01", 1, 96, len(data)))
        ko, ks, ro, rs, co, cs = fields[4:10]
        self.assertEqual(data[ko:ko + ks], kernel())
        self.assertEqual((ro, rs), (0, 0))
        self.assertEqual(data[co:co + cs], b"-v keepsyms=1\0")
        self.assertEqual(ko % 16, 0)
        self.assertEqual(co % 16, 0)

    def test_ramdisk_and_determinism(self):
        a = pack_xnu.pack(kernel(), b"ramdisk\0contents", "-v rd=md0")
        self.assertEqual(a, pack_xnu.pack(kernel(), b"ramdisk\0contents", "-v rd=md0"))
        fields = pack_xnu.HEADER.unpack_from(a)
        self.assertEqual(a[fields[6]:fields[6] + fields[7]], b"ramdisk\0contents")

    def test_unsupported_inputs(self):
        for offset, value in ((0, 0), (4, 12), (8, 2), (12, 12)):
            data = bytearray(kernel()); struct.pack_into("<I", data, offset, value)
            with self.assertRaises(ValueError): pack_xnu.pack(bytes(data))
        with self.assertRaises(ValueError): pack_xnu.pack(b"\x1f\x8b")

    def test_command_line_limits(self):
        pack_xnu.pack(kernel(), command_line="a" * 607)
        for text in ("a" * 608, "bad\0arg", "bad\narg", "中文"):
            with self.assertRaises((ValueError, UnicodeError)):
                pack_xnu.pack(kernel(), command_line=text)

    def test_c_runtime_agrees(self):
        scratch = ROOT / "out/tests"; scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="xnu-payload-", dir=scratch) as directory:
            path = Path(directory) / "fixture.payload"
            for disk in (b"", bytes(range(255))):
                path.write_bytes(pack_xnu.pack(kernel(), disk))
                result = subprocess.run([str(ROOT / "out/tests/xnu_abi_test"), "--payload", str(path)],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_cli_rejects_overwriting_source(self):
        scratch = ROOT / "out/tests"; scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="xnu-payload-", dir=scratch) as directory:
            path = Path(directory) / "kernel"; path.write_bytes(kernel())
            result = subprocess.run([sys.executable, str(ROOT / "build/pack-xnu.py"),
                "--kernel", str(path), "--output", str(path)], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(path.read_bytes(), kernel())


if __name__ == "__main__":
    unittest.main()
