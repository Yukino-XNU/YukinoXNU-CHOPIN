#!/usr/bin/env python3
"""Prepare the pinned iOS HFSX root locally; never write a phone or block device."""
import argparse
import fcntl
import hashlib
import importlib.util
import json
import os
import plistlib
from pathlib import Path
import re
import fnmatch
import struct
import subprocess
import uuid

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT/'build/tools/ios-root/bin'
WORK = ROOT/'out/ios-root'
spec = importlib.util.spec_from_file_location('hfsroot', ROOT/'build/mk-hfs-root.py')
hfs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hfs)
spec = importlib.util.spec_from_file_location('ios_identity', ROOT/'build/ios-identity.py')
ios_identity = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ios_identity)


def digest(path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(8*1024*1024), b''):
            value.update(block)
    return value.hexdigest()


def component_check(pin, report, directory):
    if report['source'] != pin:
        raise ValueError('extracted components do not match firmware pin')
    result = {}
    for role in ('OS', 'SystemOS', 'AppOS'):
        item = report['components'][role]
        if Path(item['file']).name != item['file']:
            raise ValueError('unsafe extracted component filename')
        path = directory/item['file']
        if path.is_symlink() or path.stat().st_size != item['size'] or digest(path) != item['sha256']:
            raise ValueError('extracted component changed: '+role)
        result[role] = path
    return result


def bootstrap_cdhash(path, cache=False):
    """Read a bounded native SHA-256 CodeDirectory, never alter a binary."""
    with path.open('rb') as stream:
        header = stream.read(65536)
        size = path.stat().st_size
        if cache:
            if header[:4] != b'dyld':
                raise ValueError('invalid shared cache header')
            offset, length = struct.unpack_from('<QQ', header, 40)
        else:
            magic, cpu, subtype, kind, count, commands = struct.unpack_from('<6I', header)
            if magic != 0xfeedfacf or cpu != 0x100000c or subtype != 0 or commands > len(header)-32:
                raise ValueError('plain ARM64 bootstrap executable required')
            at, found = 32, []
            for _ in range(count):
                cmd, length = struct.unpack_from('<II', header, at)
                if length < 8 or length % 8 or at+length > 32+commands:
                    raise ValueError('invalid bootstrap load command')
                if cmd == 0x1d:
                    found.append(struct.unpack_from('<II', header, at+8))
                at += length
            if at != 32+commands or len(found) != 1:
                raise ValueError('one bootstrap code signature required')
            offset, length = found[0]
        if not 12 <= length <= 64*1024*1024 or offset+length > size:
            raise ValueError('invalid bootstrap signature range')
        stream.seek(offset)
        signature = stream.read(length)
    magic, length, count = struct.unpack_from('>III', signature)
    if magic != 0xfade0cc0 or length > len(signature) or 12+count*8 > length:
        raise ValueError('invalid bootstrap signature index')
    found = []
    for index in range(count):
        kind, at = struct.unpack_from('>II', signature, 12+8*index)
        if at+8 > length:
            raise ValueError('invalid code signature slot offset')
        magic, size = struct.unpack_from('>II', signature, at)
        if size < 8 or at+size > length:
            raise ValueError('invalid code signature slot size')
        if kind == 0:
            cd = signature[at:at+size]
            if magic != 0xfade0c02 or size < 44 or cd[36:38] != bytes((32, 2)):
                raise ValueError('native SHA-256 CodeDirectory required')
            found.append(hashlib.sha256(cd).digest()[:20].hex())
    if len(found) != 1:
        raise ValueError('one primary CodeDirectory required')
    return found[0]


def bootstrap_check(points):
    result = {name: bootstrap_cdhash(points['OS']/'root'/name.lstrip('/'))
              for name in ('/sbin/launchd', '/usr/lib/dyld')}
    caches = points['SystemOS']/'root/System/Library/Caches/com.apple.dyld'
    for path in sorted(caches.iterdir()):
        if not path.name.endswith('.symbols'):
            result['/System/Library/Caches/com.apple.dyld/'+path.name] = bootstrap_cdhash(path, True)
    patch = (ROOT/'platform/common/xnu/8796/0025-pinned-ios-bootstrap-entitlements.patch').read_text()
    table = patch.split('yukino_ios_boot_hashes[][CS_CDHASH_LEN] = {', 1)[1].split('+};', 1)[0]
    pinned = {''.join(re.findall(r'0x([0-9a-f]{2})', line)) for line in table.splitlines() if '+    {' in line}
    if pinned != set(result.values()):
        raise ValueError('firmware bootstrap CodeDirectories differ from the kernel policy')
    return result


def migration_state(nodes, build, host_uuid, work=None):
    """Prepare same-build completion preferences for AnyHost and CurrentHost."""
    host_uuid = str(uuid.UUID(host_uuid)).upper()
    if not re.fullmatch(r'[0-9A-Za-z]{3,32}', build):
        raise ValueError('invalid migration build')
    work = Path(work or WORK/'gui')
    work.mkdir(parents=True, exist_ok=True)
    prefs='/private/var/mobile/Library/Preferences'
    host=prefs+'/ByHost'
    nodes[host]=(1,501,501,0o755,host,'',hfs.HFS_EPOCH)
    values={'LastSystemVersion':build,
            'DMUserDataDisposition':{'SyntheticDidUpgrade':False,'buildVersion':build}}
    names=[prefs+'/com.apple.migration.plist']
    names += [host+'/com.apple.migration.'+value+'.plist' for value in (host_uuid,host_uuid.lower())]
    for i,name in enumerate(names):
        path=work/('migration-%d.plist'%i)
        path.write_bytes(plistlib.dumps(values))
        nodes[name]=(2,501,501,0o600,name,str(path),hfs.HFS_EPOCH)
    return names


def gui_restore(nodes, build, host_uuid):
    """Restore-created GUI state; leave Setup and activation state untouched."""
    work=WORK/'gui'
    work.mkdir(parents=True,exist_ok=True)
    for name,uid,gid,mode in (
            ('/private/var/containers/Bundle',33,33,0o755),
            ('/private/var/containers/Data/System',0,0,0o755),
            ('/private/var/containers/Shared/SystemGroup',0,0,0o755),
            ('/private/var/containers/Temp',0,0,0o755),
            ('/private/var/mobile',501,501,0o755),
            ('/private/var/mobile/Library',501,501,0o755),
            ('/private/var/mobile/Library/Preferences',501,501,0o755)):
        nodes[name]=(1,uid,gid,mode,name,'',hfs.HFS_EPOCH)
    migration_state(nodes,build,host_uuid,work)
    audio='/Library/Audio/Plug-Ins/HAL/VirtualAudio.plugin'
    for name,item in list(nodes.items()):
        if name==audio or name.startswith(audio+'/'):
            target=name.replace('/HAL/','/HAL.disabled/',1)
            del nodes[name]
            nodes[target]=(*item[:4],target,*item[5:])
        if fnmatch.fnmatch(name,'/System/Library/Frameworks/MediaToolbox.framework/*/SubServerConfiguration.plist'):
            data=plistlib.loads(Path(item[5]).read_bytes())
            data['StartRecorderServer']=False
            path=work/('media-'+hashlib.sha256(name.encode()).hexdigest()[:16]+'.plist')
            path.write_bytes(plistlib.dumps(data))
            nodes[name]=(*item[:5],str(path),item[6])


def desktop_state(nodes, work):
    """Explicit development-only Setup completion; preserve normal GUI roots.

    The matching boot profile advertises a development device, as ios-sweet
    does. Do not invent activation certificates, MCM container identities or
    passcode records. mobileactivationd creates its own container/state.
    """
    work=Path(work);work.mkdir(parents=True,exist_ok=True)
    prefs={
        'com.apple.purplebuddy': {'SetupDone':True,'SetupFinishedAllSteps':True,
                                 'SetupVersion':11,'daemonizeNeedsToRun':False},
        'com.apple.purplebuddy.notbackedup': {key:False for key in (
            'ShouldRunDiagnosticsMiniBuddy','ShouldRunHSA2MiniBuddy',
            'ShouldRunKeychainSyncMiniBuddy','ShouldRunMesaMiniBuddy',
            'ShouldRunPaymentMiniBuddy','ShouldRunStandardMiniBuddy','SilentICDPUpgrade')},
        'com.apple.managedconfiguration.notbackedup': {
            'LockdownActivationIndicatesCloudConfigurationAvailable':False},
        'com.apple.springboard': {'MCForceShowCloudConfigurationUI':False},
    }
    for name,values in prefs.items():
        target='/private/var/mobile/Library/Preferences/'+name+'.plist'
        if target in nodes:raise ValueError('existing desktop preference requires an explicit merge: '+target)
        path=work/(name+'.plist');path.write_bytes(plistlib.dumps(values,fmt=plistlib.FMT_BINARY))
        nodes[target]=(2,501,501,0o600,target,str(path),hfs.HFS_EPOCH)
    return list(nodes)


def assemble(mounts, boot_identity, gui=False, build=None, host_uuid=None):
    nodes = {}
    for role, prefix in [('OS', ''), ('SystemOS', '/private/preboot/Cryptexes/OS'),
                         ('AppOS', '/private/preboot/Cryptexes/App')]:
        items, _ = hfs.entries(mounts[role]/'root')
        for item in items:
            kind, uid, gid, mode, name, source, mtime = item
            name = prefix+name if name != '/' else prefix or '/'
            if name in nodes and nodes[name][0] != kind:
                raise ValueError('cryptex mount directory type conflict: '+name)
            nodes[name] = (kind, uid, gid, mode, name, source, mtime)

    # Match ios-sweet's ignition_level=1 layout. Copies deliberately replace
    # hard links until the userspace HFS writer implements their inode format.
    aliases = 0
    def symlink_parent(name):
        parent = Path(name).parent.as_posix()
        while parent != '/':
            if parent in nodes and nodes[parent][0] == 3:
                return True
            parent = Path(parent).parent.as_posix()
        return False
    for role in ('OS', 'App'):
        prefix = '/private/preboot/Cryptexes/'+role
        for name, item in list(nodes.items()):
            if not name.startswith(prefix+'/') or item[0] == 1:
                continue
            target = name[len(prefix):]
            if target not in nodes and not symlink_parent(target):
                nodes[target] = (*item[:4], target, *item[5:])
                aliases += 1

    # Restore-created writable directories required even for early launchd.
    for name, uid, gid, mode in (
            ('/dev', 0, 0, 0o755), ('/private/var/run', 0, 0, 0o755),
            ('/private/var/tmp', 0, 0, 0o1777),
            ('/private/var/keybags', 0, 0, 0o700),
            ('/private/var/db/diagnostics', 272, 272, 0o751),
            ('/private/var/db/diagnostics/timesync', 272, 272, 0o755),
            ('/private/var/db/uuidtext', 272, 272, 0o755)):
        nodes[name] = (1, uid, gid, mode, name, '', hfs.HFS_EPOCH)
    empty = WORK/'empty'
    empty.write_bytes(b'')
    for name in ('diagnostics', 'diagnostics/timesync', 'uuidtext'):
        name = '/private/var/db/'+name+'/.migrated'
        nodes[name] = (2, 272, 272, 0o644, name, str(empty), hfs.HFS_EPOCH)
    # No content protection/SEP on this experimental HFS root. MobileKeyBag's
    # no-crypto path still requires a plain plist container; it holds no keys.
    bag = WORK/'systembag.kb'
    bag.write_bytes(plistlib.dumps({'KeyBagKeys': b'YukinoXNU unprotected test bag'}))
    name = '/private/var/keybags/systembag.kb'
    nodes[name] = (2, 0, 0, 0o600, name, str(bag), hfs.HFS_EPOCH)

    # /sbin/mount binds the selected preboot firmware subtree over the OS
    # directory. Keep an independent copy rather than a self-referential link.
    firmware = '/usr/standalone/firmware'
    prefix = '/private/preboot/'+boot_identity.upper()
    for name, item in list(nodes.items()):
        if name == firmware or name.startswith(firmware+'/'):
            target = prefix+name
            nodes[target] = (*item[:4], target, *item[5:])

    if gui:
        if not build:raise ValueError('GUI root needs an explicit firmware build')
        gui_restore(nodes,build,host_uuid)
    for name in list(nodes):
        parent = Path(name).parent.as_posix()
        while parent != '/':
            if parent not in nodes:
                nodes[parent] = (1, 0, 0, 0o755, parent, '', hfs.HFS_EPOCH)
            elif nodes[parent][0] != 1:
                raise ValueError('image path crosses a symlink/file: '+name)
            parent = Path(parent).parent.as_posix()
    items = sorted(nodes.values(), key=lambda item: (item[4].count('/'), item[4]))
    data = sum((Path(item[5]).stat().st_size+4095)//4096*4096 if item[0] == 2 else
               4096 if item[0] == 3 else 0 for item in items)
    for required in ('/sbin/launchd', '/usr/lib/dyld', '/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64'):
        if required not in nodes or nodes[required][0] != 2:
            raise ValueError('missing native userland dependency: '+required)
    return items, data, aliases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=WORK/'ios-20H392.hfs')
    parser.add_argument('--size-mib', type=int)
    parser.add_argument('--plan-only', action='store_true', help='validate all source entries without creating the image')
    parser.add_argument('--gui', action='store_true', help='prepare restore-created GUI directories and CPU-renderer settings')
    args = parser.parse_args()
    WORK.mkdir(parents=True, exist_ok=True)
    pin = json.loads((ROOT/'ipsw/source.json').read_text())
    directory = ROOT/'ipsw/extracted'/pin['build']
    report = json.loads((directory/'components.json').read_text())
    boot_identity = ios_identity.verify(directory/'BuildManifest.plist', pin)
    host_uuid = ios_identity.platform_uuid(directory/'BuildManifest.plist', pin)
    # Parallel invocations must not reuse or tear down each other's FUSE mounts.
    with (WORK/'.lock').open('w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        sources = component_check(pin, report, directory)
        mounted, points = [], {}
        try:
            for role, source in sources.items():
                point = WORK/'mounts'/role
                point.mkdir(parents=True, exist_ok=True)
                if os.path.ismount(point) or any(point.iterdir()):
                    raise ValueError('mountpoint already in use: '+str(point))
                subprocess.run([str(TOOLS/'apfs-fuse'), '-o', 'ro', str(source), str(point)],
                               stdin=subprocess.DEVNULL, check=True)
                mounted.append(point)
                if not os.path.ismount(point) or not (point/'root').is_dir():
                    raise ValueError('APFS read-only mount failed: '+role)
                points[role] = point
            boot_hashes = bootstrap_check(points)
            items, data, aliases = assemble(points, boot_identity,args.gui,pin['build'],host_uuid)
            provenance = {'firmware': pin, 'components': report['components'],
                          'local_boot_identity_sha384': boot_identity,
                          'cryptex_aliases': aliases, 'bootstrap_cdhashes': boot_hashes,
                          'apple_binaries_modified': False,
                          'gui_restore_state': args.gui,
                          'migration_platform_uuid': host_uuid if args.gui else None,
                          'metadata_limits': ['hardlinks expanded', 'no extended attributes or file flags'],
                          'phone_storage_driver_ready': False, 'apple_launchd_started': False}
            plan = {'entries': len(items), 'data_bytes': data, **provenance}
            (WORK/'plan.json').write_text(json.dumps(plan, indent=2)+'\n')
            print('Verified root plan: %d entries, %.2f GiB of file data' % (len(items), data/1024**3), flush=True)
            if not args.plan_only:
                hfs.create_items(items, data, args.output, args.size_mib, provenance, journaled=True)
                command = ['python3', str(ROOT/'build/check-ios-root.py'), str(args.output),
                           '--report', str(args.output)+'.preflight.json']
                subprocess.run(command+(['--gui','--migration-ready'] if args.gui else []), check=True)
        finally:
            for point in reversed(mounted):
                subprocess.run(['fusermount3', '-u', str(point)], check=True)


if __name__ == '__main__':
    main()
