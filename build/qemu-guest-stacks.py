#!/usr/bin/env python3
"""Capture bounded ARM64 guest stacks through a local QEMU GDB socket."""
import argparse
import json
from pathlib import Path
import socket
import struct
import subprocess


class Remote:
    def __init__(self,path):
        self.wire=socket.socket(socket.AF_UNIX)
        self.wire.settimeout(10)
        self.wire.connect(str(path))

    def byte(self):
        value=self.wire.recv(1)
        if not value:raise ValueError('GDB disconnected')
        return value

    def receive(self):
        while self.byte()!=b'$':pass
        data=bytearray()
        while True:
            value=self.byte()
            if value==b'#':break
            data.extend(value)
            if len(data)>65536:raise ValueError('GDB packet exceeds limit')
        checksum=int(self.byte()+self.byte(),16)
        if sum(data)%256!=checksum:raise ValueError('GDB checksum mismatch')
        self.wire.sendall(b'+')
        decoded=bytearray();i=0
        while i<len(data):
            value=data[i];i+=1
            if value==ord('}'):
                if i==len(data):raise ValueError('truncated GDB escape')
                value=data[i]^0x20;i+=1
            elif value==ord('*'):
                if not decoded or i==len(data):raise ValueError('invalid GDB repeat')
                count=data[i]-29;i+=1
                if count<0 or len(decoded)+count>65536:raise ValueError('invalid GDB repeat size')
                decoded.extend(bytes([decoded[-1]])*count);continue
            decoded.append(value)
        return decoded.decode('ascii')

    def send(self,text):
        data=text.encode('ascii')
        self.wire.sendall(b'$'+data+b'#'+('%02x' % (sum(data)%256)).encode())

    def command(self,text):
        self.send(text)
        result=self.receive()
        if result.startswith('E'):raise ValueError('GDB error: '+result)
        return result


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('socket',type=Path)
    p.add_argument('--kernel',type=Path,required=True,help='matching unstripped Mach-O')
    p.add_argument('--output',type=Path,required=True)
    args=p.parse_args()
    root=Path(__file__).resolve().parent.parent
    nm=root/'build/tools/llvm/usr/lib/llvm-18/bin/llvm-nm'
    text=subprocess.check_output([str(nm),'-n',str(args.kernel)],text=True)
    symbols=[]
    for line in text.splitlines():
        fields=line.split()
        if len(fields)==3:
            try:symbols.append((int(fields[0],16),fields[2]))
            except ValueError:pass
    def symbol(address):
        import bisect
        index=bisect.bisect_right(symbols,(address,chr(0x10ffff)))-1
        if index<0 or address-symbols[index][0]>65536:return hex(address)
        base,name=symbols[index]
        return name+'+'+hex(address-base)
    remote=Remote(args.socket)
    result={'kernel':str(args.kernel.resolve()),'cpus':[]}
    try:
        remote.command('qSupported')
        remote.command('?')
        # QEMU only reports an asynchronous interrupt after the RSP client has
        # entered continue mode, even when the VM was already running on attach.
        remote.send('c')
        if remote.byte()!=b'+':raise ValueError('GDB continue was not acknowledged')
        remote.wire.sendall(b'\x03')
        result['stop']=remote.receive()
        threads=[]
        reply=remote.command('qfThreadInfo')
        while reply.startswith('m'):
            threads.extend(reply[1:].split(','))
            if len(threads)>64:raise ValueError('too many guest CPUs')
            reply=remote.command('qsThreadInfo')
        for thread in threads:
            remote.command('Hg'+thread)
            data=bytes.fromhex(remote.command('g'))
            if len(data)<33*8:raise ValueError('ARM64 register file required')
            registers=struct.unpack_from('<33Q',data)
            fp,lr,sp,pc=registers[29:33]
            item={'thread':thread,'pc':hex(pc),'symbol':symbol(pc),'lr':hex(lr),
                  'sp':hex(sp),'fp':hex(fp),'frames':[]}
            for _ in range(20):
                if not fp or fp&15:break
                try:parent,ret=struct.unpack('<QQ',bytes.fromhex(remote.command('m%x,10' % fp)))
                except (ValueError,struct.error):break
                item['frames'].append({'address':hex(ret),'symbol':symbol(ret)})
                if parent<=fp or parent-fp>1024*1024:break
                fp=parent
            result['cpus'].append(item)
    finally:
        try:remote.command('D')
        finally:
            remote.wire.close()
            args.output.parent.mkdir(parents=True,exist_ok=True)
            args.output.write_text(json.dumps(result,indent=2)+'\n')
    print('Captured %d guest CPU stacks: %s' % (len(result['cpus']),args.output))


if __name__=='__main__':main()
