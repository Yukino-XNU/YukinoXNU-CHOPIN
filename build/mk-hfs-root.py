#!/usr/bin/env python3
"""Create an HFSX image from a directory without sudo or a writable mount."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import stat
import struct
import subprocess
import unicodedata

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / 'build/tools/ios-root/bin'
HFS_EPOCH = 2082844800


def hfs_name(name):
    # TN1150: HFS+ uses Unicode 3.2 decomposition, excluding these ranges.
    parts, run = [], ''
    for char in name:
        if 0x2000 <= ord(char) <= 0x2fff or 0xf900 <= ord(char) <= 0xfaff or 0x2f800 <= ord(char) <= 0x2faff:
            parts.extend((unicodedata.ucd_3_2_0.normalize('NFD', run), char))
            run = ''
        else:
            run += char
    text = ''.join(parts)+unicodedata.ucd_3_2_0.normalize('NFD', run)
    if not text or text in ('.', '..') or '/' in text or '\0' in text:
        raise ValueError('invalid HFS filename: '+repr(name))
    if len(text.encode('utf-16-be')) > 510:
        raise ValueError('HFS filename exceeds 255 UTF-16 units')
    return text


def entries(tree, root_owned=False):
    result = []
    data_bytes = 0
    def visit(host, image):
        nonlocal data_bytes
        info = host.lstat()
        kind = 1 if stat.S_ISDIR(info.st_mode) else 2 if stat.S_ISREG(info.st_mode) else 3 if stat.S_ISLNK(info.st_mode) else 0
        if not kind:
            raise ValueError('unsupported source file type: '+str(host))
        if kind == 2:
            source = str(host.resolve())
            data_bytes += (info.st_size+4095)//4096*4096
        elif kind == 3:
            source = os.readlink(host)
            data_bytes += 4096
        else:
            source = ''
        uid, gid = (0, 0) if root_owned else (info.st_uid, info.st_gid)
        mtime = max(0, min(0xffffffff, int(info.st_mtime)+HFS_EPOCH))
        result.append((kind, uid, gid, stat.S_IMODE(info.st_mode), image, source, mtime))
        if kind == 1:
            names = set()
            for child in sorted(host.iterdir(), key=lambda p: p.name):
                name = hfs_name(child.name)
                if name in names:
                    raise ValueError('HFS filename normalization collision: '+str(child))
                names.add(name)
                visit(child, image.rstrip('/')+'/'+name)
    if tree.is_symlink() or not tree.is_dir():
        raise ValueError('source must be a directory')
    visit(tree.resolve(), '/')
    return result, data_bytes


def manifest_write(path, items):
    if not 0 < len(items) <= 1000000:
        raise ValueError('invalid image entry count')
    with path.open('xb') as output:
        output.write(struct.pack('<8sII', b'YUKHFS01', len(items), 0))
        for kind, uid, gid, mode, name, source, mtime in items:
            name, source = name.encode('utf-8'), source.encode('utf-8')
            output.write(struct.pack('<8I', kind, uid, gid, mode, len(name), len(source), mtime, 0))
            output.write(name); output.write(source)


def create_items(items, data, output, size_mib=None, provenance=None, journaled=False):
    minimum = data+max(32*1024*1024, data//5)+len(items)*2048
    size = size_mib*1024*1024 if size_mib else (minimum+1024**2-1)//1024**2*1024**2
    if size < minimum or size % 4096:
        raise ValueError('image too small for data and HFS metadata reserve')
    output = output.absolute()
    if output.exists() or output.is_symlink():
        raise ValueError('refusing to overwrite output')
    output.parent.mkdir(parents=True, exist_ok=True)
    work = output.with_name(output.name+'.work')
    manifest = output.with_name(output.name+'.manifest')
    manifest_write(manifest, items)
    with work.open('xb') as stream:
        stream.truncate(size)
    options = ['-s', '-J', '8M'] if journaled else ['-s']
    subprocess.run([str(TOOLS/'mkfs.hfsplus'), *options, '-v', 'YukinoRoot', '-U', '0', '-G', '0', '-M', '0755', str(work)], check=True)
    subprocess.run([str(TOOLS/'hfs-image'), str(work), str(manifest)], check=True)
    # Fail closed: never publish an image with a bad catalog/allocation bitmap.
    subprocess.run([str(TOOLS/'fsck.hfsplus'), '-f', '-n', str(work)], check=True)
    work.replace(output)
    h = hashlib.sha256()
    with output.open('rb') as stream:
        for block in iter(lambda: stream.read(8*1024*1024), b''):
            h.update(block)
    output.with_name(output.name+'.json').write_text(json.dumps({
        'filesystem': 'HFSX', 'journaled': journaled, 'entries': len(items),
        'data_bytes': data, 'image_bytes': size, 'sha256': h.hexdigest(),
        'provenance': provenance, 'host_privileges_required': False,
        'hardlinks': 'copied as separate files', 'extended_attributes_copied': False,
        'file_flags_copied': False, 'fsck_passed': True}, indent=2)+'\n')
    print('HFSX root image: '+str(output))


def create(tree, output, size_mib=None, root_owned=False):
    items, data = entries(tree, root_owned)
    create_items(items, data, output, size_mib,
                 {'source': str(tree.resolve()), 'root_owned': root_owned})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tree', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--size-mib', type=int)
    parser.add_argument('--root-owned', action='store_true', help='use root:wheel for a self-built test tree')
    args = parser.parse_args()
    create(args.tree, args.output, args.size_mib, args.root_owned)


if __name__ == '__main__':
    main()
