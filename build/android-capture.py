#!/usr/bin/env python3
"""Build the offline root capture APK. Downloads pinned SDK/JDK into build/tools."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tarfile
import urllib.request
import zipfile

ROOT=Path(__file__).resolve().parent.parent
TOOLS=ROOT/'build/tools/android-capture'
OUT=ROOT/'out/android-capture'
SOURCE=ROOT/'build/android/capture'


def digest(path):
    h=hashlib.sha256()
    with path.open('rb') as f:
        for b in iter(lambda:f.read(1048576),b''):h.update(b)
    return h.hexdigest()


def fetch(spec):
    p=TOOLS/spec['file']
    if not p.exists() or digest(p)!=spec['sha256']:
        partial=p.with_suffix(p.suffix+'.partial')
        print('Downloading '+p.name,flush=True)
        with urllib.request.urlopen(spec['url'],timeout=60) as r,partial.open('wb') as f:shutil.copyfileobj(r,f)
        if digest(partial)!=spec['sha256']:
            partial.unlink();raise ValueError('Toolchain checksum mismatch: '+p.name)
        partial.replace(p)
    return p


def unpack(archive,target):
    if target.exists():shutil.rmtree(target)
    target.mkdir(parents=True)
    if archive.suffix=='.zip':
        with zipfile.ZipFile(archive) as z:
            for i in z.infolist():
                p=target/i.filename
                if not p.resolve().is_relative_to(target.resolve()):raise ValueError('Unsafe archive path')
                z.extract(i,target)
                mode=(i.external_attr>>16)&0o777
                if mode and p.is_file():p.chmod(mode)
    else:
        with tarfile.open(archive) as t:
            for i in t.getmembers():
                p=target/i.name
                if not p.resolve().is_relative_to(target.resolve()):raise ValueError('Unsafe archive path')
                if i.issym() or i.islnk():
                    link=(p.parent/i.linkname) if i.issym() else target/i.linkname
                    if not link.resolve().is_relative_to(target.resolve()):raise ValueError('Unsafe archive link')
            t.extractall(target,filter='data')


def run(command,env):
    subprocess.run([str(x) for x in command],check=True,env=env)


def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--test',action='store_true');args=parser.parse_args()
    if platform.system()!='Linux' or platform.machine() not in ('x86_64','amd64'):
        parser.error('The pinned APK toolchain currently supports Linux x86_64.')
    TOOLS.mkdir(parents=True,exist_ok=True);OUT.mkdir(parents=True,exist_ok=True)
    pins=json.loads((SOURCE/'tools.json').read_text())
    sdk=TOOLS/'build-tools/android-15';android=TOOLS/'platform/android-35/android.jar'
    if not (sdk/'aapt2').exists():unpack(fetch(pins['build_tools']),TOOLS/'build-tools')
    if not android.exists():unpack(fetch(pins['platform']),TOOLS/'platform')
    home=os.environ.get('JAVA_HOME');java=Path(home)/'bin/java' if home else None
    if java is None and shutil.which('javac'):java=Path(shutil.which('javac')).resolve().with_name('java')
    if java is None or not java.exists():
        jdk=TOOLS/'jdk/jdk-17.0.2'
        if not (jdk/'bin/java').exists():unpack(fetch(pins['jdk']),TOOLS/'jdk')
        java=jdk/'bin/java'
    javac=java.with_name('javac');keytool=java.with_name('keytool')
    if not javac.exists():raise ValueError('A full JDK is required, not a JRE')
    env=os.environ.copy();env['JAVA_HOME']=str(java.parent.parent);env['PATH']=str(java.parent)+os.pathsep+env.get('PATH','');env['TMPDIR']=str(OUT)
    classes=OUT/'classes';dex=OUT/'dex';generated=OUT/'generated'
    for p in (classes,dex,generated):
        if p.exists():shutil.rmtree(p)
        p.mkdir()
    if args.test:
        tests=OUT/'host-tests';tests.mkdir(exist_ok=True)
        run([javac,'-d',tests,SOURCE/'src/org/yukinoxnu/capture/Fdt.java',ROOT/'build/tests/AndroidCaptureFdtTest.java'],env)
        run([java,'-cp',tests,'org.yukinoxnu.capture.AndroidCaptureFdtTest'],env)
        run([javac,'-d',tests,SOURCE/'src/org/yukinoxnu/capture/CapturePlan.java',ROOT/'build/tests/AndroidCapturePlanTest.java'],env)
        run([java,'-cp',tests,'org.yukinoxnu.capture.AndroidCapturePlanTest'],env)
    resources=OUT/'resources.apk'
    run([sdk/'aapt2','link','--manifest',SOURCE/'AndroidManifest.xml','-I',android,'--java',generated,'-o',resources],env)
    sources=sorted((SOURCE/'src').rglob('*.java'))+sorted(generated.rglob('*.java'))
    bootcp=str(android)+os.pathsep+str(sdk/'core-lambda-stubs.jar')
    run([javac,'-encoding','UTF-8','-source','8','-target','8','-bootclasspath',bootcp,'-d',classes,*sources],env)
    run([java,'-cp',sdk/'lib/d8.jar','com.android.tools.r8.D8','--lib',android,'--min-api','26','--output',dex,*sorted(classes.rglob('*.class'))],env)
    unsigned=OUT/'unsigned.apk';shutil.copyfile(resources,unsigned)
    with zipfile.ZipFile(unsigned,'a',compression=zipfile.ZIP_DEFLATED) as z:
        for p in sorted(dex.glob('*.dex')):z.write(p,p.name)
    aligned=OUT/'aligned.apk';run([sdk/'zipalign','-f','-p','4',unsigned,aligned],env)
    signing=TOOLS/'signing';signing.mkdir(exist_ok=True);key=signing/'capture-development.jks'
    if not key.exists():
        run([keytool,'-genkeypair','-keystore',key,'-alias','capture','-storepass','android','-keypass','android','-keyalg','RSA','-keysize','3072','-validity','10000','-dname','CN=YukinoXNU Development','-storetype','JKS','-noprompt'],env)
        key.chmod(0o600)
    apk=OUT/'YukinoXNU-Capture.apk'
    run([java,'-jar',sdk/'lib/apksigner.jar','sign','--ks',key,'--ks-key-alias','capture','--ks-pass','pass:android','--key-pass','pass:android','--out',apk,aligned],env)
    run([java,'-jar',sdk/'lib/apksigner.jar','verify','--verbose',apk],env)
    run([sdk/'zipalign','-c','-p','4',apk],env)
    (OUT/'SHA256SUMS').write_text(digest(apk)+'  '+apk.name+'\n')
    (OUT/'build.json').write_text(json.dumps({'apk':apk.name,'sha256':digest(apk),'bytes':apk.stat().st_size,'min_sdk':26,'target_sdk':35,'signing':'local development key; not checked into source','device_tested':False,'sources':{str(p.relative_to(ROOT)):digest(p) for p in [SOURCE/'AndroidManifest.xml',SOURCE/'tools.json',*sources] if p.is_relative_to(SOURCE)}},indent=2)+'\n')
    print('APK: '+str(apk))


if __name__=='__main__':main()
