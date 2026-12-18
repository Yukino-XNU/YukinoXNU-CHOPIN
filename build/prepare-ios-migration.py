#!/usr/bin/env python3
"""Clone a prepared GUI HFS image and add missing CurrentHost migration state."""
import argparse
import fcntl
import importlib.util
import json
from pathlib import Path
import plistlib
import stat
import subprocess

ROOT=Path(__file__).resolve().parent.parent


def module(name,file):
    spec=importlib.util.spec_from_file_location(name,ROOT/'build'/file)
    value=importlib.util.module_from_spec(spec);spec.loader.exec_module(value);return value


def prepare(base,output):
    ios=module('ios_root','prepare-ios-root.py')
    checker=module('ios_check','check-ios-root.py')
    if(base.is_symlink() or not stat.S_ISREG(base.stat().st_mode) or
       output.exists() or output.is_symlink() or output.resolve()==base.resolve()):
        raise ValueError('regular base and distinct new output required')
    output=output.absolute();output.parent.mkdir(parents=True,exist_ok=True)
    work=output.with_name(output.name+'.work');directory=output.with_name(output.name+'.migration')
    if work.exists() or directory.exists():
        raise ValueError('previous work exists; choose a new output')
    pin=json.loads((ROOT/'ipsw/source.json').read_text())
    manifest=ROOT/'ipsw/extracted'/pin['build']/'BuildManifest.plist'
    host_uuid=ios.ios_identity.platform_uuid(manifest,pin)
    ios.ios_identity.verify(manifest,pin)
    checker.check(base,gui=True)
    nodes={};names=ios.migration_state(nodes,pin['build'],host_uuid,directory)
    # The base must already carry the matching AnyHost state. Never remove or
    # replace existing catalog records through this incremental operation.
    reader=ios.TOOLS/'hfs-read'
    expected=plistlib.loads(Path(nodes[names[0]][5]).read_bytes())
    actual=plistlib.loads(subprocess.check_output([str(reader),str(base),names[0]]))
    if actual!=expected:raise ValueError('base migration preference differs; regenerate the root instead')
    del nodes[names[0]]
    for name in names[1:]:
        exists=subprocess.run([str(reader),str(base),name,'--stat'],capture_output=True)
        if exists.returncode==0:raise ValueError('CurrentHost state already exists; inspect it instead')
        if b'required image path missing' not in exists.stderr:raise ValueError('cannot inspect base path')
    items=sorted(nodes.values(),key=lambda value:(value[4].count('/'),value[4]))
    plan=directory/'entries.bin';ios.hfs.manifest_write(plan,items)
    subprocess.run(['cp','--reflink=auto','--sparse=always','--no-clobber','--',str(base),str(work)],check=True)
    work.chmod(0o644)
    subprocess.run([str(ios.TOOLS/'hfs-image'),str(work),str(plan)],check=True)
    subprocess.run([str(ios.TOOLS/'fsck.hfsplus'),'-f','-n',str(work)],check=True)
    report=checker.check(work,gui=True,migration=True)
    report.update(base_image=str(base.resolve()),platform_uuid=host_uuid,added_paths=list(nodes),
                  apple_binaries_modified=False,setup_state_modified=False,activation_state_modified=False)
    report['sha256']=ios.digest(work)
    work.replace(output);report['image']=str(output)
    output.chmod(0o444)
    output.with_name(output.name+'.json').write_text(json.dumps(report,indent=2)+'\n')
    print('Prepared same-build migration state: '+str(output),flush=True)
    return report


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--base',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    work=ROOT/'out/ios-root';work.mkdir(parents=True,exist_ok=True)
    with (work/'.lock').open('w') as lock:
        fcntl.flock(lock,fcntl.LOCK_EX)
        prepare(args.base,args.output)


if __name__=='__main__':main()
