import base64
import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("capture_device", Path(__file__).parents[1] / "capture-device.py")
capture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(capture)


class FakeAdb:
    def __init__(self, unstable=False, pstore=b"old Android console\n"):
        self.unstable = unstable
        self.pstore = pstore
        self.hash_reads = {}
        self.full_reads = []
        self.images = {}
        for slot in ("a", "b"):
            for name in ("boot", "vendor_boot", "init_boot", "dtbo"):
                self.images[name + "_" + slot] = (name + slot).encode().ljust(8192, slot.encode())
        self.fdt = bytearray(40)
        self.fdt[:4] = b"\xd0\x0d\xfe\xed"
        struct.pack_into(">I", self.fdt, 4, 40)

    def __call__(self, command, **kwargs):
        args = command[1:]
        if args[:2] == ["shell", "getprop"]:
            values = {"ro.product.device": "corot", "ro.board.platform": "mt6985",
                      "ro.boot.slot_suffix": "_b"}
            data = values.get(args[2], "").encode() + b"\n"
        elif args == ["shell", "su", "-c", "id"]:
            data = b"uid=0(root)\n"
        else:
            assert args[:4] == ["shell", "-T", "su", "-c"], command
            pipeline = shlex.split(args[4])[0]
            body = pipeline.split("; ", 1)[1].rsplit(" | base64", 1)[0]
            assert "of=" not in body, "device write attempted"
            if body == "cat /sys/firmware/fdt":
                raw = self.fdt
            elif body == "dd if=/sys/fs/pstore/console-ramoops-0 bs=4096 count=257 2>/dev/null":
                if self.pstore is None:
                    return subprocess.CompletedProcess(command, 1, stdout=b"", stderr=b"not available")
                raw = self.pstore
            else:
                match = re.search(r"/dev/block/by-name/(\w+)", body)
                assert match, body
                name = match.group(1)
                image = self.images[name]
                if body.startswith("blockdev --getsize64 "):
                    raw = str(len(image)).encode()
                elif body.startswith("sha256sum "):
                    self.hash_reads[name] = self.hash_reads.get(name, 0) + 1
                    digest = "0" * 64 if self.unstable and self.hash_reads[name] == 2 else hashlib.sha256(image).hexdigest()
                    raw = digest.encode() + b"  partition\n"
                elif body.startswith("dd if=") and "bs=4096 " in body:
                    raw = image[:4096]
                elif body.startswith("dd if=") and "bs=1048576 " in body:
                    self.full_reads.append(name)
                    raw = image
                else:
                    raise AssertionError(body)
            data = base64.b64encode(raw) + b"\n"
        return subprocess.CompletedProcess(command, 0, stdout=data, stderr=b"")


class CaptureTest(unittest.TestCase):
    def run_capture(self, output, fake, *options):
        argv = ["capture-device.py", "--output", str(output), *options, "--images", "boot"]
        with patch.object(sys, "argv", argv), patch.object(capture.subprocess, "run", fake), \
                patch.dict(capture.os.environ, {"ANDROID_SERIAL": ""}), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            capture.main()

    def test_both_slots_are_exact_and_checked_twice(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); fake = FakeAdb()
            self.run_capture(root, fake, "--slots", "both")
            report = json.loads((root / "device.json").read_text())
            self.assertEqual(report["slot"], "_b")
            self.assertEqual(report["captured_slots"], ["_a", "_b"])
            self.assertEqual(set(report["images"]), {"boot_a", "boot_b"})
            for name in ("boot_a", "boot_b"):
                self.assertEqual((root / (name + ".img")).read_bytes(), fake.images[name])
                self.assertEqual(fake.hash_reads[name], 2)
            self.assertFalse(list(root.glob("*.partial")))

    def test_active_slot_keeps_original_report_keys(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); fake = FakeAdb()
            self.run_capture(root, fake)
            report = json.loads((root / "device.json").read_text())
            self.assertEqual(report["images"]["boot"]["partition"], "boot_b")
            self.assertFalse((root / "boot_a.img").exists())

    def test_changed_partition_is_not_published(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with self.assertRaisesRegex(RuntimeError, "changed during capture"):
                self.run_capture(root, FakeAdb(unstable=True))
            self.assertFalse((root / "boot_b.img").exists())
            self.assertFalse(list(root.glob("*.partial")))

    def test_existing_backup_metadata_is_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); old = b'{"saved":true}\n'
            (root / "device.json").write_bytes(old)
            fake = FakeAdb()
            with self.assertRaises(SystemExit): self.run_capture(root, fake)
            self.assertEqual((root / "device.json").read_bytes(), old)
            self.assertFalse(fake.full_reads)
            self.assertFalse((root / "live.dtb").exists())

    def test_preexisting_partial_is_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); partial = root / "boot_b.img.partial"
            partial.write_bytes(b"previous interrupted transfer")
            with self.assertRaises(FileExistsError): self.run_capture(root, FakeAdb())
            self.assertEqual(partial.read_bytes(), b"previous interrupted transfer")
            self.assertFalse((root / "boot_b.img").exists())

    def test_pstore_is_exact_and_marker_is_reported(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            data = b"YukinoXNU: entered at EL1\nYukinoXNU: corot ramoops diagnostic v1 attached\n"
            self.run_capture(root, FakeAdb(pstore=data), "--pstore")
            self.assertEqual((root / "console-ramoops-0").read_bytes(), data)
            info = json.loads((root / "device.json").read_text())["pstore"]
            self.assertTrue(info["lk_diagnostic_marker"])
            self.assertEqual(info["sha256"], hashlib.sha256(data).hexdigest())

    def test_missing_pstore_is_unknown_not_a_negative_entry_result(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.run_capture(root, FakeAdb(pstore=None), "--pstore")
            self.assertEqual(json.loads((root / "device.json").read_text())["pstore"],
                             {"status": "unavailable"})
            self.assertFalse((root / "console-ramoops-0").exists())

    def test_legacy_lk_marker_is_still_recognized(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.run_capture(root, FakeAdb(pstore=b"lk: corot ramoops diagnostic v1 attached\n"), "--pstore")
            self.assertTrue(json.loads((root / "device.json").read_text())["pstore"]["lk_diagnostic_marker"])

    def test_verified_snapshot_is_saved_separately(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            text = b"YukinoXNU: corot ramoops diagnostic v1 attached\n"
            data = (f"YXS1 0 {len(text):08x} {zlib.crc32(text):08x}\n".encode() +
                    b"".join(text[at:at+32].hex().encode()+b"\n" for at in range(0,len(text),32)) + b"YXE1\n")
            self.run_capture(root, FakeAdb(pstore=data), "--pstore")
            self.assertEqual((root / "console-ramoops-0").read_bytes(), data)
            self.assertEqual((root / "console-ramoops-0.verified.txt").read_bytes(), text)
            info = json.loads((root / "device.json").read_text())["pstore"]
            self.assertTrue(info["lk_diagnostic_marker"])
            self.assertEqual(info["debug_snapshot"]["status"], "verified")
            self.assertEqual(info["debug_snapshot"]["sha256"], hashlib.sha256(text).hexdigest())

    def test_corrupt_snapshot_is_never_silently_repaired(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            data = b"YXS1 0 00000001 00000000\n41\nYXE1\n\x00"
            self.run_capture(root, FakeAdb(pstore=data), "--pstore")
            self.assertEqual((root / "console-ramoops-0").read_bytes(), data)
            self.assertFalse((root / "console-ramoops-0.verified.txt").exists())
            info = json.loads((root / "device.json").read_text())["pstore"]
            self.assertEqual(info["debug_snapshot"]["status"], "unverified")
            self.assertEqual(info["non_ascii_or_control_bytes"], 1)

    def test_oversized_pstore_is_not_saved(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with self.assertRaisesRegex(RuntimeError, "unexpected pstore console size"):
                self.run_capture(root, FakeAdb(pstore=b"x" * (1024 * 1024 + 1)), "--pstore")
            self.assertFalse((root / "console-ramoops-0").exists())


if __name__ == "__main__":
    unittest.main()
