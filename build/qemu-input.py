#!/usr/bin/env python3
"""Drive the opt-in QEMU HID fixture through a local GDB Unix socket."""
import argparse
import importlib.util
import json
from pathlib import Path
import struct
import subprocess
import time

ROOT=Path(__file__).resolve().parent.parent
spec=importlib.util.spec_from_file_location('guest',ROOT/'build/qemu-guest-stacks.py')
guest=importlib.util.module_from_spec(spec);spec.loader.exec_module(guest)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('socket',type=Path)
    p.add_argument('--kernel',type=Path,required=True,help='matching unstripped Mach-O')
    commands=p.add_subparsers(dest='command',required=True)
    tap=commands.add_parser('tap');tap.add_argument('x',type=int);tap.add_argument('y',type=int)
    drag=commands.add_parser('drag')
    for name in ('x1','y1','x2','y2'):drag.add_argument(name,type=int)
    drag.add_argument('--ms',type=int,default=400)
    button=commands.add_parser('button');button.add_argument('key',choices=('power','volume-up','volume-down','home'))
    screenshot=commands.add_parser('screenshot',help='capture the fixed QEMU RAM canvas as raw BGRA')
    screenshot.add_argument('--output',type=Path,required=True)
    args=p.parse_args()
    if args.command=='drag' and not 80<=args.ms<=5000:p.error('drag duration must be 80..5000 ms')
    nm=ROOT/'build/tools/llvm/usr/lib/llvm-18/bin/llvm-nm'
    symbols=subprocess.check_output([str(nm),'-g',str(args.kernel)],text=True)
    matches=[int(line.split()[0],16) for line in symbols.splitlines()
             if len(line.split())==3 and line.split()[-1]=='_yukino_qemu_input']
    if len(matches)!=1:raise ValueError('kernel has no unique QEMU input fixture')
    address=matches[0];remote=guest.Remote(args.socket);events=[]
    def stop_after(seconds):
        remote.send('c')
        if remote.byte()!=b'+':raise ValueError('GDB continue was not acknowledged')
        time.sleep(seconds)
        remote.wire.sendall(b'\x03');remote.receive()
    def read():
        # An EL0 CPU may have kernel address translation disabled. Pick a CPU
        # whose current translation can read the opt-in kernel mailbox; never
        # guess its physical address or change guest page-table registers.
        reply=remote.command('qfThreadInfo');threads=[]
        while reply.startswith('m'):
            threads.extend(reply[1:].split(','))
            if len(threads)>64:raise ValueError('too many guest CPUs')
            reply=remote.command('qsThreadInfo')
        for thread in threads:
            remote.command('Hg'+thread)
            try:data=bytes.fromhex(remote.command('m%x,20' % address))
            except ValueError:continue
            values=struct.unpack('<8I',data)
            if values[0]!=0x5951494e:raise ValueError('opt-in RAM-display QEMU fixture is not ready')
            return values
        raise ValueError('no stopped CPU can translate the QEMU input mailbox')
    def event(kind,x,y,down,delay=.04):
        previous=read();seq=(previous[1]+1)&0xffffffff
        if not 0<=x<16384 or not 0<=y<16384:raise ValueError('coordinates out of range')
        packet=struct.pack('<8I',previous[0],seq,kind,x,y,down,previous[6],0)
        if remote.command('M%x,20:%s' % (address,packet.hex()))!='OK':raise ValueError('GDB write refused')
        deadline=time.monotonic()+5
        while True:
            stop_after(delay);values=read()
            if values[6]==seq:
                if values[7]:raise ValueError('guest refused HID command: '+str(values[7]))
                break
            if time.monotonic()>deadline:raise ValueError('guest did not consume HID command')
        events.append({'seq':seq,'kind':kind,'x':x,'y':y,'down':down})
    try:
        remote.command('qSupported');remote.command('?');stop_after(.001);read()
        if args.command=='tap':
            event(1,args.x,args.y,1,.08);event(1,args.x,args.y,0)
        elif args.command=='drag':
            steps=max(4,min(40,args.ms//40))
            for i in range(steps+1):
                event(1,round(args.x1+(args.x2-args.x1)*i/steps),
                      round(args.y1+(args.y2-args.y1)*i/steps),1,args.ms/steps/1000)
            event(1,args.x2,args.y2,0)
        elif args.command=='button':
            key=('power','volume-up','volume-down','home').index(args.key)
            event(2,key,0,1,.08);event(2,key,0,0)
        else:
            output=args.output.resolve()
            if output.exists() or args.output.is_symlink():raise ValueError('capture output already exists')
            if any(ord(c)<32 for c in str(output)):raise ValueError('control character in capture path')
            output.parent.mkdir(parents=True,exist_ok=True)
            # The runner owns QMP. Use this same stopped GDB session to avoid
            # a second QMP client blocking on the exclusive monitor socket.
            command='pmemsave 0x5d002000 0x%x %s' % (1220*2712*4,json.dumps(str(output)))
            remote.send('qRcmd,'+command.encode('ascii').hex())
            while True:
                reply=remote.receive()
                if reply=='OK':break
                if reply.startswith('O'):raise ValueError(bytes.fromhex(reply[1:]).decode('utf-8','replace'))
                raise ValueError('QEMU refused framebuffer capture: '+reply)
            if output.stat().st_size!=1220*2712*4:raise ValueError('short framebuffer capture')
    finally:
        try:remote.command('D')
        finally:remote.wire.close()
    report={'fixture_commands_consumed':bool(events),'physical_device_tested':False,'events':events}
    if args.command=='screenshot':report['framebuffer_capture']={'file':str(output),'width':1220,'height':2712,'stride':4880,'format':'BGRA'}
    print(json.dumps(report))


if __name__=='__main__':main()
