#!/usr/bin/env python3
"""Generate or verify the local boot identity from the pinned BuildManifest."""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import struct
import subprocess
import uuid

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT/'application/include/lk/ios_identity.h'

# UI compatibility facts only. Do not import Apple MMIO, chipset capabilities,
# syscfg placeholders, security assertions or activation state into our tree.
PRODUCT_UI = ('product-name', 'product-description', 'compatible-device-fallback',
              'compatible-app-variant', 'artwork-scale-factor', 'artwork-device-idiom',
              'artwork-device-subtype', 'artwork-display-gamut', 'artwork-dynamic-displaymode')


def product_metadata(image):
    raw = image.read_bytes()
    def der(at):
        if at+2 > len(raw):
            raise ValueError('truncated IM4P')
        tag, size = raw[at:at+2]
        at += 2
        if size & 128:
            count = size & 127
            if not 1 <= count <= 4 or at+count > len(raw):
                raise ValueError('invalid IM4P length')
            size = int.from_bytes(raw[at:at+count], 'big')
            at += count
        if size > len(raw)-at:
            raise ValueError('truncated IM4P payload')
        return tag, at, at+size
    tag, at, end = der(0)
    if tag != 0x30 or end != len(raw):
        raise ValueError('invalid IM4P sequence')
    items = []
    while at < end:
        tag, start, at = der(at)
        if at > end:
            raise ValueError('invalid IM4P child')
        items.append((tag, raw[start:at]))
    if (len(items) < 4 or items[0] != (0x16, b'IM4P') or
            items[1] != (0x16, b'dtre') or items[3][0] != 4 or
            any(tag == 4 for tag, _ in items[4:])):
        raise ValueError('not an unencrypted DeviceTree IM4P')
    data = items[3][1]
    if data[:4] in (b'bvx2', b'bvx1', b'bvxn', b'bvx-'):
        data = subprocess.check_output([str(ROOT/'build/tools/ios-root/bin/lzfse'), '-decode'], input=data)
    if len(data) > 4*1024*1024:
        raise ValueError('DeviceTree exceeds inspection limit')
    found = []
    def node(at, depth):
        if depth > 16 or at+8 > len(data):
            raise ValueError('invalid DeviceTree node')
        props, children = struct.unpack_from('<II', data, at)
        at += 8
        if props > 1024 or children > 1024:
            raise ValueError('excessive DeviceTree entries')
        values = {}
        for _ in range(props):
            if at+36 > len(data):
                raise ValueError('truncated DeviceTree property')
            name = data[at:at+32].split(b'\0')[0].decode('ascii')
            size, = struct.unpack_from('<I', data, at+32)
            at += 36
            length = size & 0xffffff
            padded = (length+3) & ~3
            if padded > len(data)-at or name in values:
                raise ValueError('invalid DeviceTree property')
            values[name] = (size >> 24, data[at:at+length])
            at += padded
        if depth == 1 and values.get('name') == (0, b'product\0'):
            found.append({k: values[k][1] for k in PRODUCT_UI
                          if k in values and not values[k][0] and len(values[k][1]) <= 128})
        for _ in range(children):
            at = node(at, depth+1)
        return at
    if node(0, 0) != len(data) or len(found) != 1 or not found[0]:
        raise ValueError('DeviceTree product UI metadata missing')
    return found[0]


def identity_values(manifest, pin):
    raw = manifest.read_bytes()
    data = plistlib.loads(raw)
    if (data['ProductBuildVersion'] != pin['build'] or
            data['ProductVersion'] != pin['version'] or
            pin['product'] not in data['SupportedProductTypes'] or
            not any(item['Info']['DeviceClass'].lower() == pin['board'].lower()
                    for item in data['BuildIdentities'])):
        raise ValueError('boot identity manifest does not match firmware pin')
    digest = hashlib.sha384(raw).digest()
    selected = next(item for item in data['BuildIdentities']
                    if item['Info']['DeviceClass'].lower() == pin['board'].lower())
    chip = int(str(selected['ApChipID']), 0)
    if not 0 < chip <= 0xffffffff:
        raise ValueError('invalid firmware compatibility chip ID')
    local_id = int.from_bytes(hashlib.sha256(b'YukinoXNU development '+raw).digest()[:8], 'little')
    return digest, chip, local_id


def platform_uuid(manifest, pin):
    """Exactly IOPlatformExpertDevice::generatePlatformUUID on native ARM64."""
    _, chip, local_id = identity_values(manifest, pin)
    namespace = bytes.fromhex('a6dd4ccbb5e84af5acddb6dc6a0542b8')
    data = namespace+struct.pack('<QI', local_id, chip)
    return str(uuid.UUID(bytes=hashlib.sha1(data).digest()[:16], version=5)).upper()


def development_metadata(local_id):
    """Stable local identity inputs; these do not describe working radios."""
    seed=struct.pack('<Q',local_id)
    def address(role):
        value=bytearray(hashlib.sha256(b'YukinoXNU development '+role+seed).digest()[:6])
        value[0]=(value[0]&0xfc)|2  # locally administered, unicast
        return bytes(value)
    return 'YKN%09X' % (local_id & 0xfffffffff),address(b'wifi'),address(b'bluetooth')


def identity(manifest, pin, product=None):
    digest, chip, local_id = identity_values(manifest, pin)
    lines = ['#pragma once',
             '/* Local iOS boot identity = SHA-384 of the pinned '+pin['build']+' BuildManifest.plist.',
             ' * This is NOT an authenticated iBoot/IM4M trust assertion. */',
             'static const unsigned char lk_ios_boot_manifest[48] = {']
    lines += ['    '+''.join('0x%02x, ' % b for b in digest[i:i+12]).rstrip()
              for i in range(0, len(digest), 12)]
    # A stable development identity for this firmware, not a hardware ECID.
    lines += ['};',
        'static const char lk_ios_product[] = '+json.dumps(pin['product'])+';',
        'static const char lk_ios_board[] = '+json.dumps(pin['board'].upper())+';',
        'static const char lk_ios_target[] = '+json.dumps(pin['board'].upper().removesuffix('AP'))+';',
        '/* Firmware protocol compatibility ID; not the MT6985 hardware ID. */',
        'static const unsigned lk_ios_chip_id = 0x%xU;' % chip,
        '/* Local development identity, not a hardware ECID. */',
        'static const unsigned long long lk_ios_development_id = 0x%xULL;' % local_id]
    serial,wifi,bluetooth=development_metadata(local_id)
    lines += ['/* Development-only identity metadata, not radio resources or Apple credentials. */',
              'static const char lk_ios_development_serial[] = '+json.dumps(serial)+';']
    for role,value in [('wifi',wifi),('bluetooth',bluetooth)]:
        lines.append('static const unsigned char lk_ios_development_'+role+'[6] = {'+
                     ', '.join('0x%02x' % b for b in value)+'};')
    if product:
        lines += ['/* UI facts from the matching DeviceTree; no Apple hardware resources. */',
                  'static const struct { char name[32]; unsigned char data[128]; unsigned size; }',
                  'lk_ios_product_ui[] = {']
        for name, value in product.items():
            encoded = ''.join('\\x%02x' % x for x in value)
            lines.append('    {"%s", "%s", %d},' % (name, encoded, len(value)))
        lines += ['};']
    return '\n'.join(lines+['']), digest.hex()


def verify(manifest, pin):
    header, digest = identity(manifest, pin, pinned_product(manifest, pin))
    if HEADER.read_text() != header:
        raise ValueError('boot identity header differs; run build/ios-identity.py --write')
    return digest


def pinned_product(manifest, pin):
    data = plistlib.loads(manifest.read_bytes())
    selected = next(item for item in data['BuildIdentities']
                    if item['Info']['DeviceClass'].lower() == pin['board'].lower())
    path = manifest.parent/'DeviceTree.im4p'
    expected = selected['Manifest']['DeviceTree']['Digest']
    actual = hashlib.sha384(path.read_bytes()).digest() if len(expected) == 48 else hashlib.sha1(path.read_bytes()).digest()
    if actual != expected:
        raise ValueError('DeviceTree digest differs from pinned BuildManifest')
    return product_metadata(path)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--write', action='store_true')
    args = p.parse_args()
    pin = json.loads((ROOT/'ipsw/source.json').read_text())
    path = ROOT/'ipsw/extracted'/pin['build']/'BuildManifest.plist'
    if args.write:
        header, _ = identity(path, pin, pinned_product(path, pin))
        HEADER.write_text(header)
    print('Local boot identity SHA-384: '+verify(path, pin))


if __name__ == '__main__':
    main()
