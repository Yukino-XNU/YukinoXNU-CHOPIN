#!/usr/bin/env python3
"""Fetch a pinned Apple IPSW and extract only its selected userland components."""
import argparse
import fcntl
import hashlib
import json
from pathlib import Path, PurePosixPath
import plistlib
import subprocess
import urllib.parse
import zipfile

ROOT = Path(__file__).resolve().parent.parent
PIN = ROOT / 'ipsw/source.json'


def digest(path, kind='sha256'):
    h = hashlib.new(kind)
    with path.open('rb') as stream:
        for data in iter(lambda: stream.read(8*1024*1024), b''):
            h.update(data)
    return h.hexdigest()


def select_components(manifest, pin):
    if manifest.get('ProductBuildVersion') != pin['build'] or manifest.get('ProductVersion') != pin['version']:
        raise ValueError('IPSW version differs from source pin')
    if pin['product'] not in manifest.get('SupportedProductTypes', []):
        raise ValueError('IPSW does not support selected product')
    identities = [i for i in manifest.get('BuildIdentities', [])
                  if i.get('Info', {}).get('DeviceClass') == pin['board']]
    identities = [i for i in identities if i.get('Info', {}).get('RestoreBehavior') == 'Erase'] or identities
    if not identities:
        raise ValueError('selected board has no build identity')
    choices = []
    for identity in identities:
        entries = identity.get('Manifest', {})
        selected = {}
        for role, key in [('OS', 'OS'), ('SystemOS', 'Cryptex1,SystemOS'),
                          ('AppOS', 'Cryptex1,AppOS'), ('DeviceTree', 'DeviceTree')]:
            entry = entries.get(key)
            if not isinstance(entry, dict):
                raise ValueError('missing firmware component: '+key)
            path = entry.get('Info', {}).get('Path')
            if not isinstance(path, str) or not path or PurePosixPath(path).is_absolute() or '..' in PurePosixPath(path).parts:
                raise ValueError('unsafe firmware component path')
            selected[role] = {'member': path, 'manifest_digest': entry.get('Digest', b'').hex()}
        choices.append(selected)
    if any(choice != choices[0] for choice in choices[1:]):
        raise ValueError('ambiguous board identities; select a restore variant explicitly')
    return choices[0]


def extract(archive, pin, output):
    output.mkdir(parents=True, exist_ok=True)
    report = {'source': pin, 'components': {}}
    with zipfile.ZipFile(archive) as package:
        names = package.namelist()
        if len(names) != len(set(names)):
            raise ValueError('duplicate ZIP member names')
        info = package.getinfo('BuildManifest.plist')
        if info.file_size > 32*1024*1024:
            raise ValueError('oversized BuildManifest')
        manifest_bytes = package.read(info)
        manifest = plistlib.loads(manifest_bytes)
        components = select_components(manifest, pin)
        (output/'BuildManifest.plist').write_bytes(manifest_bytes)
        for role, component in components.items():
            info = package.getinfo(component['member'])
            if info.is_dir() or info.file_size > 32*1024**3:
                raise ValueError('invalid component size')
            target = output / (role+('.im4p' if role == 'DeviceTree' else '.dmg'))
            partial = target.with_suffix(target.suffix+'.part')
            if target.exists():
                expected = component['manifest_digest']
                if target.is_symlink() or target.stat().st_size != info.file_size or not expected:
                    raise ValueError('existing extracted component differs: '+role)
                kind = {40: 'sha1', 64: 'sha256', 96: 'sha384'}.get(len(expected))
                if not kind or digest(target, kind) != expected:
                    raise ValueError('existing extracted component digest mismatch: '+role)
                report['components'][role] = {**component, 'file': target.name, 'size': info.file_size,
                                              'sha256': digest(target)}
                print(role+': already verified', flush=True)
                continue
            hashes = {kind: hashlib.new(kind) for kind in ('sha1', 'sha256', 'sha384')}
            size = 0
            with package.open(info) as source, partial.open('xb') as dest:
                for data in iter(lambda: source.read(8*1024*1024), b''):
                    dest.write(data); size += len(data)
                    for h in hashes.values():
                        h.update(data)
            if size != info.file_size:
                raise ValueError('truncated component')
            expected = component['manifest_digest']
            if expected and expected not in [h.hexdigest() for h in hashes.values()]:
                raise ValueError('BuildManifest digest mismatch: '+role)
            partial.replace(target)
            report['components'][role] = {**component, 'file': target.name, 'size': size,
                                          'sha256': hashes['sha256'].hexdigest()}
            print(role+': '+str(target), flush=True)
    (output/'components.json').write_text(json.dumps(report, indent=2)+'\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage', choices=('fetch', 'extract'))
    args = parser.parse_args()
    pin = json.loads(PIN.read_text())
    url = urllib.parse.urlsplit(pin['url'])
    if url.scheme != 'https' or not (url.hostname or '').endswith('.cdn-apple.com') or url.username or url.password:
        raise ValueError('pinned firmware must use an Apple HTTPS CDN')
    if Path(pin['filename']).name != pin['filename']:
        raise ValueError('invalid firmware filename')
    target = ROOT / 'ipsw' / pin['filename']
    with (ROOT/'ipsw/.fetch.lock').open('w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if args.stage == 'fetch' and not target.exists():
            partial = target.with_suffix('.ipsw.part')
            if partial.is_symlink():
                raise ValueError('firmware partial must be a regular file')
            if not partial.exists() or partial.stat().st_size < pin['size']:
                subprocess.run(['curl', '--fail', '--location', '--proto', '=https', '--retry', '3',
                                '--connect-timeout', '30', '--continue-at', '-', '--output', str(partial), pin['url']], check=True)
            if partial.stat().st_size != pin['size'] or digest(partial) != pin['sha256']:
                raise ValueError('IPSW size or SHA256 mismatch')
            partial.replace(target)
        if target.stat().st_size != pin['size'] or digest(target) != pin['sha256']:
            raise ValueError('IPSW size or SHA256 mismatch')
        print('Apple IPSW SHA256 verified: '+str(target), flush=True)
        if args.stage == 'extract':
            extract(target, pin, ROOT/'ipsw/extracted'/pin['build'])


if __name__ == '__main__':
    main()
