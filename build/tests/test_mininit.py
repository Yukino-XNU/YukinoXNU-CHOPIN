#!/usr/bin/env python3
"""Verify the test PID 1 container and every actual code-signature page hash."""
import importlib.util
from pathlib import Path
import struct
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('mininit', ROOT / 'build/mininit.py')
init = importlib.util.module_from_spec(spec)
spec.loader.exec_module(init)


class MininitTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = ROOT / 'out/tests/mininit'
        cls.directory.mkdir(parents=True, exist_ok=True)
        cls.obj = cls.directory / 'init.o'
        compiler = ROOT / 'build/tools/llvm/usr/lib/llvm-18/bin/clang'
        if not compiler.exists():
            raise unittest.SkipTest('Darwin toolchain unavailable')
        subprocess.run([str(compiler), '--target=arm64-apple-macos13.5', '-c',
                        str(ROOT / 'xnu/user/init.S'), '-o', str(cls.obj)], check=True)
        cls.object_data = cls.obj.read_bytes()

    def test_entry_and_native_sha256_signature(self):
        code, entry = init.text_section(self.object_data)
        image = init.executable(self.object_data)
        self.assertEqual(image[init.CODE:init.CODE+len(code)], code)
        self.assertEqual(len(image) % init.PAGE, 0)
        offset = 32
        thread = sig = None
        for _ in range(struct.unpack_from('<I', image, 16)[0]):
            cmd, length = struct.unpack_from('<II', image, offset)
            if cmd == 5:
                thread = struct.unpack_from('<Q', image, offset+16+32*8)[0]
            elif cmd == 0x1d:
                sig = struct.unpack_from('<II', image, offset+8)
            offset += length
        self.assertEqual(thread, init.BASE+init.CODE+entry)
        start, size = sig
        magic, length, count, kind, cd_offset = struct.unpack_from('>5I', image, start)
        self.assertEqual((magic, length, count, kind), (0xfade0cc0, size, 1, 0))
        cd = start+cd_offset
        values = struct.unpack_from('>9I4B', image, cd)
        self.assertEqual((values[0], values[2], values[3], values[6], values[7], values[8]),
                         (0xfade0c02, 0x20400, 0x302, 0, 4, init.PAGE))
        self.assertEqual(values[9:], (32, 2, 0, 12))
        # Independently recompute all hashes. Padding is outside the signed range.
        from hashlib import sha256
        for slot in range(4):
            want = sha256(image[4096*slot:4096*(slot+1)]).digest()
            pos = cd+values[4]+32*slot
            self.assertEqual(image[pos:pos+32], want)
        damaged = bytearray(image)
        damaged[init.CODE] ^= 1
        self.assertNotEqual(sha256(damaged[:4096]).digest(), image[cd+values[4]:cd+values[4]+32])

    def test_reject_bad_objects(self):
        for obj in (b'', self.object_data[:31], self.object_data[:150]):
            with self.assertRaises(ValueError):
                init.executable(obj)
        corrupted = bytearray(self.object_data)
        struct.pack_into('<I', corrupted, 4, 0x1000007)
        with self.assertRaises(ValueError):
            init.executable(corrupted)
        # A global undefined reference creates a relocation and requires linking.
        source = self.directory / 'relocation.S'
        source.write_text('.text\n.globl _start\n_start: bl _external\n')
        binary = self.directory / 'relocation.o'
        compiler = ROOT / 'build/tools/llvm/usr/lib/llvm-18/bin/clang'
        subprocess.run([str(compiler), '--target=arm64-apple-macos13.5', '-c', str(source), '-o', str(binary)], check=True)
        with self.assertRaisesRegex(ValueError, 'relocations'):
            init.executable(binary.read_bytes())

    def test_negative_entitlement_fixture_has_valid_hashes(self):
        spec = importlib.util.spec_from_file_location('fixtures', ROOT / 'build/mininit-fixtures.py')
        fixtures = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(fixtures)
        image = fixtures.entitled(init.executable(self.object_data))
        start = init.PAGE
        magic, length, count, kind, cd_offset, ent_kind, ent_offset = struct.unpack_from('>7I', image, start)
        self.assertEqual((magic, count, kind, ent_kind), (0xfade0cc0, 2, 0, 5))
        cd = start+cd_offset
        hash_offset, _, special, slots = struct.unpack_from('>4I', image, cd+16)
        self.assertEqual((special, slots), (5, 4))
        from hashlib import sha256
        for slot in range(slots):
            pos = cd+hash_offset+32*slot
            self.assertEqual(image[pos:pos+32], sha256(image[slot*4096:(slot+1)*4096]).digest())
        ent = image[start+ent_offset:start+length]
        self.assertEqual(struct.unpack_from('>II', ent), (0xfade7171, len(ent)))
        self.assertEqual(image[cd+hash_offset-160:cd+hash_offset-128], sha256(ent).digest())


if __name__ == '__main__':
    unittest.main()
