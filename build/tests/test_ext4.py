#!/usr/bin/env python3
"""Actual e2fsprogs images, never a mounted filesystem or phone command."""
from pathlib import Path
import shutil
import subprocess
import unittest
import re
import struct

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "out/tests/ext4-fixtures"


def run(*args):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True, text=True)


class ReadOnlyExt4(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        OUT.mkdir(parents=True, exist_ok=True)
        cls.tree = OUT / "tree"
        (cls.tree / "APCFG/APRDEB").mkdir(parents=True, exist_ok=True)
        cls.expected = cls.tree / "APCFG/APRDEB/WIFI"
        cls.expected.write_bytes(bytes((i * 31 + 7) % 251 for i in range(7000)))
        (cls.tree / "oversized").write_bytes(b"a" * 8193)
        link = cls.tree / "link"
        if not link.is_symlink():
            link.symlink_to("APCFG")

    def reader(self, image, path="/APCFG/APRDEB/WIFI", expected=None):
        run(ROOT / "out/tests/ext4_test", image, path, expected or self.expected)

    def image(self, name, size, extra=()):
        p = OUT / name
        with p.open("wb") as f:
            f.truncate(32 * 1024 * 1024)
        run("mke2fs", "-q", "-F", "-t", "ext4", "-b", size, "-d", self.tree, *extra, p)
        return p

    def test_real_formats(self):
        for size in (1024, 2048, 4096):
            with self.subTest(size=size):
                p = self.image(f"ext4-{size}.img", size)
                self.reader(p)
                for path in ("/missing", "/link/APRDEB/WIFI", "/APCFG/../APCFG/APRDEB/WIFI", "/oversized", "/APCFG//APRDEB/WIFI"):
                    self.reader(p, path, "reject")

    def test_direct_and_indirect(self):
        p = self.image("indirect.img", 1024, ("-O", "^extent,^64bit,^metadata_csum"))
        # More than twelve directory blocks exercises the single indirect map.
        commands = OUT / "large-directory.commands"
        commands.write_text("".join(f"write {self.expected} /APCFG/APRDEB/filler-{i:04d}\n" for i in range(800))
                            + f"write {self.expected} /APCFG/APRDEB/LAST\n")
        run("debugfs", "-w", "-f", commands, p)
        self.reader(p, "/APCFG/APRDEB/LAST")

    def test_checksums_features_and_truncation(self):
        p = self.image("original.img", 4096)
        image = p.read_bytes()
        table = int.from_bytes(image[4096 + 8:4096 + 12], "little")
        inode_size = int.from_bytes(image[1024 + 88:1024 + 90], "little")
        directory = int(run("debugfs", "-R", "blocks /APCFG/APRDEB", p).stdout.split()[0])
        for offset in (1024 + 104, 4096 + 8, table * 4096 + inode_size + 40, directory * 4096 + 8):
            q = OUT / f"corrupt-{offset}.img"
            shutil.copyfile(p, q)
            with q.open("r+b") as f:
                f.seek(offset); v = f.read(1); f.seek(offset); f.write(bytes([v[0] ^ 1]))
            self.reader(q, expected="reject")
        q = OUT / "truncated.img"
        q.write_bytes(p.read_bytes()[:4096])
        self.reader(q, expected="reject")

    def test_external_extent_nodes(self):
        # Reserve real blocks with e2fsprogs, then construct a bounded synthetic
        # extent-tree chain. This tests tree traversal/checksums, not fsck repair.
        p = self.image("extent-tree.img", 4096)
        nodes_file = OUT / "nodes.bin"
        nodes_file.write_bytes(b"x" * (5 * 4096))
        run("debugfs", "-w", "-R", f"write {nodes_file} /nodes", p)
        nodes = [int(v) for v in run("debugfs", "-R", "blocks /nodes", p).stdout.split()]
        self.assertEqual(len(nodes), 5)
        ino = int(re.search(r"Inode: (\d+)", run("debugfs", "-R", "stat /APCFG/APRDEB/WIFI", p).stdout)[1])
        data = bytearray(p.read_bytes())

        def crc(seed, value):
            for b in value:
                seed ^= b
                for _ in range(8):
                    seed = (seed >> 1) ^ (0x82F63B78 if seed & 1 else 0)
            return seed

        table = int.from_bytes(data[4104:4108], "little")
        inode_size = int.from_bytes(data[1112:1114], "little")
        at = table * 4096 + (ino - 1) * inode_size
        old = bytes(data[at + 40:at + 100])
        self.assertEqual(int.from_bytes(old[6:8], "little"), 0)
        seed = crc(0xFFFFFFFF, data[1128:1144])
        seed = crc(seed, struct.pack("<I", ino))
        seed = crc(seed, data[at + 100:at + 104])
        for level, number in enumerate(nodes):
            block = bytearray(4096)
            struct.pack_into("<HHHHI", block, 0, 0xF30A, 1, 340, level, 0)
            if level:
                struct.pack_into("<IIHH", block, 12, 0, nodes[level - 1], 0, 0)
            else:
                self.assertEqual(int.from_bytes(old[2:4], "little"), 1)
                block[12:24] = old[12:24]
            struct.pack_into("<I", block, 4092, crc(seed, block[:4092]))
            data[number * 4096:(number + 1) * 4096] = block
        root = bytearray(60)
        struct.pack_into("<HHHHI", root, 0, 0xF30A, 1, 4, 5, 0)
        struct.pack_into("<IIHH", root, 12, 0, nodes[-1], 0, 0)
        data[at + 40:at + 100] = root
        data[at + 124:at + 126] = b"\0\0"
        data[at + 130:at + 132] = b"\0\0"
        checksum = crc(seed, data[at:at + inode_size])
        struct.pack_into("<H", data, at + 124, checksum & 65535)
        struct.pack_into("<H", data, at + 130, checksum >> 16)
        p.write_bytes(data)
        self.reader(p)
        for number in nodes:
            q = OUT / f"extent-corrupt-{number}.img"
            damaged = bytearray(data)
            damaged[number * 4096 + 12] ^= 1
            q.write_bytes(damaged)
            self.reader(q, expected="reject")
        q = self.image("unsupported.img", 4096, ("-O", "^metadata_csum"))
        with q.open("r+b") as f:
            f.seek(1024 + 96); v = int.from_bytes(f.read(4), "little")
            f.seek(1024 + 96); f.write((v | 0x10).to_bytes(4, "little"))
        self.reader(q, expected="reject")


if __name__ == "__main__":
    unittest.main()
