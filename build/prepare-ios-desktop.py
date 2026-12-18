#!/usr/bin/env python3
"""Clone a pristine prepared root with opt-in development Setup completion."""
import argparse
import fcntl
import importlib.util
import json
from pathlib import Path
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
    work=output.with_name(output.name+'.work');directory=output.with_name(output.name+'.desktop')
    if work.exists() or directory.exists():raise ValueError('previous work exists; choose a new output')
    checker.check(base,gui=True,migration=True)
    nodes={};ios.desktop_state(nodes,directory)
    for name in nodes:
        exists=subprocess.run([str(ios.TOOLS/'hfs-read'),str(base),name,'--stat'],capture_output=True)
        if exists.returncode==0:raise ValueError('use a pristine base without existing Setup preferences')
        if b'required image path missing' not in exists.stderr:raise ValueError('cannot inspect base path')
    plan=directory/'entries.bin';ios.hfs.manifest_write(plan,list(nodes.values()))
    subprocess.run(['cp','--reflink=auto','--sparse=always','--no-clobber','--',str(base),str(work)],check=True)
    work.chmod(0o644)
    subprocess.run([str(ios.TOOLS/'hfs-image'),str(work),str(plan)],check=True)
    subprocess.run([str(ios.TOOLS/'fsck.hfsplus'),'-f','-n',str(work)],check=True)
    report=checker.check(work,gui=True,migration=True,desktop=True)
    report.update(base_image=str(base.resolve()),added_paths=list(nodes),apple_binaries_modified=False,
                  requires_boot_argument='yukino-desktop=1',
                  activation_certificates_created=False,passcode_records_modified=False)
    report['sha256']=ios.digest(work)
    work.replace(output);output.chmod(0o444);report['image']=str(output)
    output.with_name(output.name+'.json').write_text(json.dumps(report,indent=2)+'\n')
    print('Prepared development desktop root: '+str(output),flush=True)
    return report

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--base',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    work=ROOT/'out/ios-root';work.mkdir(parents=True,exist_ok=True)
    with (work/'.lock').open('w') as lock:
        fcntl.flock(lock,fcntl.LOCK_EX);prepare(args.base,args.output)

if __name__=='__main__':main()
