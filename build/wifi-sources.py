#!/usr/bin/env python3
"""Fetch/check pinned corot connectivity sources locally; never access a phone."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent.parent
PIN = ROOT/'platform/mediatek/MT6985/wifi-source.json'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='verify existing source without network or changes')
    args = parser.parse_args()
    pin = json.loads(PIN.read_text())
    target = ROOT/'build/tools/mt6985-modules'
    def git(*words):
        return subprocess.check_output(['git', '-C', str(target), *words], text=True).strip()
    if not args.check:
        if not target.exists():
            subprocess.run(['git', 'clone', '--filter=blob:none', '--no-checkout','--branch',pin['branch'],
                            pin['repository'], str(target)], check=True)
            subprocess.run(['git','-C',str(target),'fetch','--depth=1','origin',pin['commit']],check=True)
            subprocess.run(['git','-C',str(target),'sparse-checkout','set',*pin['directories']],check=True)
            subprocess.run(['git','-C',str(target),'checkout','--detach',pin['commit']],check=True)
        if target.is_symlink() or not (target/'.git').is_dir():
            raise ValueError('expected dedicated, non-symlink source checkout')
        if git('status', '--porcelain', '--untracked-files=all'):
            raise ValueError('source checkout has local changes; refusing to overwrite')
        if git('rev-parse', 'HEAD') != pin['commit']:
            raise ValueError('existing source is a different revision; preserve it before fetching')
        subprocess.run(['git','-C',str(target),'sparse-checkout','set',*pin['directories']],check=True)
        subprocess.run(['git','-C',str(target),'read-tree','-mu',pin['commit']],check=True)
    if git('rev-parse','HEAD') != pin['commit']:
        raise ValueError('connectivity commit mismatch')
    for name, expected in pin['files'].items():
        path = target/name
        if path.is_symlink() or hashlib.sha256(path.read_bytes()).hexdigest()!=expected:
            raise ValueError('connectivity source differs: '+name)
    print('Pinned connectivity source verified; Wi-Fi runtime/firmware is not enabled.')


if __name__ == '__main__':
    main()
