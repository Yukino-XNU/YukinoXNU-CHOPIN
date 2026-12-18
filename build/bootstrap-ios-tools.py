#!/usr/bin/env python3
"""Build pinned Linux APFS readers and HFS+ image tools without host installation."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parent.parent
PREFIX = ROOT / 'build/tools/ios-root'
BUILD = ROOT / 'out/ios-tools'
spec = importlib.util.spec_from_file_location('fetch', ROOT / 'build/xnu-linux.py')
fetch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fetch)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs', type=int, default=8)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    manifest = json.loads((ROOT / 'build/ios-tools.json').read_text())
    PREFIX.mkdir(parents=True, exist_ok=True)
    BUILD.mkdir(parents=True, exist_ok=True)
    def package(pin):
        return fetch.fetch_file('https://archive.ubuntu.com/ubuntu/'+pin['path'], pin['sha256'])
    with ThreadPoolExecutor(max_workers=4) as workers:
        archives = list(workers.map(package, manifest['packages']))
    for archive in archives:
        subprocess.run(['dpkg-deb', '-x', str(archive), str(PREFIX)], check=True)
    sources = {name: fetch.fetch_source(pin) for name, pin in manifest['sources'].items()}
    cmake = PREFIX / 'usr/bin/cmake'
    env = os.environ.copy()
    env['LD_LIBRARY_PATH'] = str(PREFIX / 'usr/lib/x86_64-linux-gnu')+':'+env.get('LD_LIBRARY_PATH', '')
    env['TMPDIR'] = str(BUILD)
    apfs = BUILD / 'apfs-source'
    if not apfs.exists():
        shutil.copytree(sources['apfs'], apfs, ignore=shutil.ignore_patterns('.git'))
        shutil.copytree(sources['lzfse'], apfs / '3rdparty/lzfse', dirs_exist_ok=True,
                        ignore=shutil.ignore_patterns('.git'))
    hfs = BUILD / 'hfsplus-source'
    shutil.copytree(sources['hfsplus'], hfs, dirs_exist_ok=True, ignore=shutil.ignore_patterns('.git'))
    for patch in sorted((ROOT / 'platform/common/libdmg-hfsplus/7ac55ec').glob('*.patch')):
        subprocess.run(['patch', '--batch', '--fuzz=0', '-p1', '-i', str(patch)], cwd=hfs, check=True)
    for name, source, target in [('apfs', apfs, 'apfs-fuse'), ('hfsplus', hfs, 'hfsplus')]:
        obj = BUILD / (name+'-obj')
        flags = ['-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_POLICY_VERSION_MINIMUM=3.5',
                 '-DCMAKE_EXE_LINKER_FLAGS=-L'+str(PREFIX / 'usr/lib/x86_64-linux-gnu')]
        if name == 'apfs':
            flags += ['-DCMAKE_C_FLAGS=-I'+str(PREFIX / 'usr/include'),
                      '-DCMAKE_CXX_FLAGS=-I'+str(PREFIX / 'usr/include')]
        with (BUILD / (name+'.log')).open('wb') as log:
            subprocess.run([str(cmake), '-S', str(source), '-B', str(obj), *flags], env=env,
                           stdout=log, stderr=subprocess.STDOUT, check=True)
            subprocess.run([str(cmake), '--build', str(obj), '--target', target, '-j', str(args.jobs)], env=env,
                           stdout=log, stderr=subprocess.STDOUT, check=True)
        print(name+': built', flush=True)
    (PREFIX / 'bin').mkdir(exist_ok=True)
    subprocess.run(['cc', '-O2', '-I'+str(sources['lzfse']/'src'),
                    str(sources['lzfse']/'src/lzfse_main.c'), str(BUILD/'apfs-obj/liblzfse.a'),
                    '-o', str(PREFIX/'bin/lzfse')], env=env, check=True)
    subprocess.run(['cc', '-O2', '-Wall', '-Wextra', '-Werror', '-I'+str(hfs/'includes'),
                    str(ROOT/'build/hfs-image.c'), str(BUILD/'hfsplus-obj/hfs/libhfs.a'),
                    str(BUILD/'hfsplus-obj/common/libcommon.a'), '-lz', '-o', str(PREFIX/'bin/hfs-image')],
                   env=env, check=True)
    subprocess.run(['cc','-O2','-Wall','-Wextra','-Werror','-I'+str(hfs/'includes'),
                    str(ROOT/'build/hfs-read.c'),str(BUILD/'hfsplus-obj/hfs/libhfs.a'),
                    str(BUILD/'hfsplus-obj/common/libcommon.a'),'-lz','-o',str(PREFIX/'bin/hfs-read')],env=env,check=True)
    for name, path in [('apfs-fuse', BUILD / 'apfs-obj/apfs-fuse'),
                       ('hfsplus', BUILD / 'hfsplus-obj/hfs/hfsplus'),
                       ('mkfs.hfsplus', PREFIX / 'sbin/mkfs.hfsplus'),
                       ('fsck.hfsplus', PREFIX / 'sbin/fsck.hfsplus')]:
        target = PREFIX / 'bin' / name
        target.unlink(missing_ok=True)
        target.symlink_to(path)
    inputs = [ROOT/'build/ios-tools.json', Path(__file__).resolve(), ROOT/'build/hfs-image.c',ROOT/'build/hfs-read.c']
    inputs += sorted((ROOT/'platform/common/libdmg-hfsplus/7ac55ec').glob('*.patch'))
    (PREFIX / 'receipt.json').write_text(json.dumps({
        'inputs': {str(path.relative_to(ROOT)): fetch.digest(path) for path in inputs},
        'host_packages_installed': False}, indent=2)+'\n')


if __name__ == '__main__':
    main()
