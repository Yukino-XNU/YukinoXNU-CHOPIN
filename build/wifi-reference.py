#!/usr/bin/env python3
"""Fetch/check the pinned shipping MT6985 Wi-Fi reference; no device access."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import time
import urllib.request

ROOT=Path(__file__).resolve().parent.parent


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check',action='store_true')
    args=parser.parse_args()
    pin=json.loads((ROOT/'platform/mediatek/MT6985/wifi-reference.json').read_text())
    target=ROOT/'build/tools/mt6639-oppo'
    if target.is_symlink():raise ValueError('reference directory must not be a symlink')
    target.mkdir(parents=True,exist_ok=True)
    for name,expected in pin['files'].items():
        parts=PurePosixPath(name)
        if parts.is_absolute() or '..' in parts.parts:raise ValueError('invalid reference path')
        path=target/name
        if not path.resolve().is_relative_to(target.resolve()) or path.is_symlink():
            raise ValueError('reference path escapes its checkout')
        if not path.exists() and not args.check:
            url=pin['repository'].replace('https://github.com/','https://raw.githubusercontent.com/')+'/'+pin['commit']+'/'+pin['prefix']+name
            for attempt in range(3):
                try:
                    with urllib.request.urlopen(urllib.request.Request(url,headers={'User-Agent':'YukinoXNU'}),timeout=25) as stream:
                        data=stream.read(4*1024*1024+1)
                    break
                except OSError:
                    if attempt==2:raise
                    time.sleep(1)
            if len(data)>4*1024*1024 or hashlib.sha256(data).hexdigest()!=expected:
                raise ValueError('reference hash mismatch: '+name)
            path.parent.mkdir(parents=True,exist_ok=True)
            partial=path.with_name(path.name+'.download')
            if partial.is_symlink():raise ValueError('refusing download symlink')
            partial.write_bytes(data);partial.replace(path)
        if hashlib.sha256(path.read_bytes()).hexdigest()!=expected:
            raise ValueError('local reference differs: '+name)
    print('Pinned MT6985 gen4m reference verified; no module loaded.')


if __name__=='__main__':main()
