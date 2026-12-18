#!/usr/bin/env python3
"""Fetch pinned corot Wi-Fi blobs and create a local LK firmware bundle."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import urllib.request
import zlib

ROOT = Path(__file__).resolve().parent.parent
PIN = ROOT/'devices/mediatek/xiaomi-corot/wifi-firmware.json'


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check',action='store_true',help='verify local files without network')
    parser.add_argument('--output',type=Path,default=ROOT/'out/corot/wifi-firmware.bin')
    args=parser.parse_args()
    pin=json.loads(PIN.read_text());directory=ROOT/'build/tools/mt6639-firmware'
    directory.mkdir(parents=True,exist_ok=True);entries=[];payload=bytearray(128)
    for item in pin['files']:
        name=item['filename']
        if Path(name).name!=name or not 0<item['size']<4*1024*1024:
            raise ValueError('invalid firmware file pin')
        path=directory/name
        if path.is_symlink():raise ValueError('firmware file must not be a symlink')
        if not path.exists() and not args.check:
            request=urllib.request.Request(item['url'],headers={'User-Agent':'YukinoXNU-firmware'})
            with urllib.request.urlopen(request,timeout=30) as stream:data=stream.read(item['size']+1)
            if len(data)!=item['size'] or hashlib.sha256(data).hexdigest()!=item['sha256']:
                raise ValueError('firmware download hash mismatch: '+name)
            partial=path.with_name(name+'.download');partial.write_bytes(data);partial.replace(path)
        data=path.read_bytes()
        if len(data)!=item['size'] or hashlib.sha256(data).hexdigest()!=item['sha256']:
            raise ValueError('local firmware hash mismatch: '+name)
        payload.extend(bytes((-len(payload))%16))
        entries.append((item['type'],len(payload),len(data),zlib.crc32(data)))
        payload.extend(data)
    if sorted(e[0] for e in entries)!=[1,2,3,4,5]:raise ValueError('exact five file roles required')
    struct.pack_into('<8sIII',payload,0,b'YUKWIFI1',1,5,len(payload))
    for i,entry in enumerate(entries):struct.pack_into('<4I',payload,32+i*16,*entry)
    args.output.parent.mkdir(parents=True,exist_ok=True)
    if args.output.is_symlink():raise ValueError('bundle must not be a symlink')
    args.output.write_bytes(payload)
    args.output.with_suffix('.json').write_text(json.dumps({'firmware_pin':str(PIN.relative_to(ROOT)),
        'sha256':hashlib.sha256(payload).hexdigest(),'size':len(payload),'entries':entries,
        'hardware_verified':False},indent=2)+'\n')
    print('Pinned corot Wi-Fi firmware bundle: '+str(args.output))


if __name__=='__main__':main()
