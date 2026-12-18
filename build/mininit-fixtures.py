#!/usr/bin/env python3
"""Pack reproducible positive and negative PID 1 fixtures; never phone images."""
import argparse
import hashlib
import importlib.util
from pathlib import Path
import struct

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('packer', ROOT / 'build/pack-xnu.py')
packer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packer)
LINE = '-v serial=3 debug=0x8 keepsyms=1 -noprogress cpus=1 yukino-irq-test=1 rd=md0 yukino-test-init=1 yukino-no-rtc=1'


def entitled(image):
    """Re-sign an otherwise valid test executable with one XML entitlement."""
    image = bytearray(image)
    at, sig_cmd = 32, None
    for _ in range(struct.unpack_from('<I', image, 16)[0]):
        cmd, length = struct.unpack_from('<II', image, at)
        if cmd == 0x1d:
            sig_cmd = at
        at += length
    if sig_cmd is None:
        raise ValueError('signed test executable required')
    sig_at, _ = struct.unpack_from('<II', image, sig_cmd+8)
    old_cd = sig_at+struct.unpack_from('>I', image, sig_at+16)[0]
    hash_offset, ident_offset = struct.unpack_from('>II', image, old_cd+16)
    cd = bytearray(image[old_cd:old_cd+hash_offset])
    if ident_offset != 88 or struct.unpack_from('>I', cd, 24)[0] != 0:
        raise ValueError('unexpected CodeDirectory')
    xml = b'<?xml version="1.0"?><plist version="1.0"><dict><key>org.yukinoxnu.test</key><true/></dict></plist>'
    blob = struct.pack('>II', 0xfade7171, len(xml)+8)+xml
    cd.extend(hashlib.sha256(blob).digest()+bytes(128))
    struct.pack_into('>I', cd, 16, len(cd))
    struct.pack_into('>I', cd, 24, 5)
    struct.pack_into('>I', cd, 4, len(cd)+(sig_at//4096)*32)
    size = 28+len(cd)+(sig_at//4096)*32+len(blob)
    struct.pack_into('<I', image, sig_cmd+12, size)
    # __LINKEDIT's filesize must cover the larger signature.
    at = 32
    for _ in range(struct.unpack_from('<I', image, 16)[0]):
        cmd, length = struct.unpack_from('<II', image, at)
        if cmd == 0x19 and image[at+8:at+24].rstrip(b'\0') == b'__LINKEDIT':
            struct.pack_into('<Q', image, at+48, size)
        at += length
    cd.extend(b''.join(hashlib.sha256(image[o:o+4096]).digest() for o in range(0, sig_at, 4096)))
    sig = struct.pack('>7I', 0xfade0cc0, size, 2, 0, 28, 5, 28+len(cd))+cd+blob
    if len(sig) != size or sig_at+size > len(image):
        raise ValueError('signature exceeds RAM device')
    image[sig_at:] = sig+bytes(len(image)-sig_at-len(sig))
    return bytes(image)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, default=ROOT / 'out/xnu/linux/kernel')
    parser.add_argument('--init', type=Path, default=ROOT / 'out/xnu/user/init')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    kernel, binary = args.kernel.read_bytes(), args.init.read_bytes()
    damaged = bytearray(binary)
    damaged[damaged.index(b'Yukino init: EL0')] = ord('Z')
    unsigned = bytearray(binary)
    at = 32
    for _ in range(struct.unpack_from('<I', unsigned, 16)[0]):
        cmd, length = struct.unpack_from('<II', unsigned, at)
        if cmd == 0x1d:
            struct.pack_into('<I', unsigned, at, 0x777)  # unknown, optional command
        at += length
    cases = {'positive': (binary, LINE), 'tampered': (bytes(damaged), LINE),
             'disabled': (binary, LINE.replace('yukino-test-init=1', 'yukino-test-init=0')),
             'entitled': (entitled(binary), LINE), 'unsigned': (bytes(unsigned), LINE)}
    args.output.mkdir(parents=True, exist_ok=True)
    for name, (ramdisk, line) in cases.items():
        (args.output / (name+'.payload')).write_bytes(packer.pack(kernel, ramdisk, line))


if __name__ == '__main__':
    main()
