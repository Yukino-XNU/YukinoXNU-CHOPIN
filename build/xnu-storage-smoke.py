#!/usr/bin/env python3
"""Boot native XNU from a local virtio HFS disk; never modify the input image."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import select
import socket
import stat
import subprocess
import time

ROOT = Path(__file__).resolve().parent.parent


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('image', type=Path)
    p.add_argument('--firmware', type=Path, help='EL3 fixture; omit for QEMU native PSCI/RNDRRS')
    p.add_argument('--entry-el', type=int, choices=(1,2), default=1,
                   help='native QEMU EL1/HVC or cold EL2/SMC handoff (without --firmware)')
    p.add_argument('--entry-fault', action='store_true',
                   help='test-only invalid EL1 instruction, verify physical fault reporting without booting XNU')
    p.add_argument('--cpus', type=int, choices=range(1, 17), default=1)
    p.add_argument('--ram', choices=('512M', '12G', '16G'))
    p.add_argument('--disk', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--read-only', action='store_true')
    p.add_argument('--snapshot', action='store_true', help='QEMU temporary overlay for large immutable root images')
    p.add_argument('--high-ram', action='store_true')
    p.add_argument('--expect-write', action='store_true', help='require test PID 1 write/read/fullsync marker')
    p.add_argument('--expect-system-action', choices=('reset','off'),
                   help='require QEMU-confirmed PSCI action from explicit native reset selftest')
    p.add_argument('--observe', action='store_true', help='capture an unfinished Apple userland boot; does not declare success')
    p.add_argument('--seconds', type=int, default=45)
    p.add_argument('--framebuffer', action='store_true', help='capture the GUI fixture RAM canvas through QMP')
    p.add_argument('--gdb', action='store_true', help='local Unix GDB socket for guest CPU/stack inspection')
    p.add_argument('--panic-hold', type=int, default=0, help='keep a failed guest available to GDB for up to 300 seconds')
    args = p.parse_args()
    if args.firmware and args.entry_el!=1:
        p.error('--entry-el=2 requires the native QEMU PSCI fixture')
    if args.entry_fault and (args.cpus!=8 or args.observe or args.expect_write or args.expect_system_action):
        p.error('--entry-fault requires the eight-CPU fixture and no userland/action expectations')
    if args.snapshot and args.read_only:
        p.error('--snapshot and --read-only are mutually exclusive')
    if not 0<=args.panic_hold<=300 or (args.panic_hold and not args.gdb):
        p.error('--panic-hold requires --gdb and a duration in 0..300')
    if ',' in str(args.disk.resolve()) or ',' in str(args.output.resolve()):
        p.error('QEMU disk/output paths cannot contain commas')
    if args.disk.is_symlink() or not stat.S_ISREG(args.disk.stat().st_mode):
        p.error('--disk must be a regular image file')
    args.output.mkdir(parents=True, exist_ok=True)
    disk = args.disk.resolve()
    if not args.read_only and not args.snapshot:
        disk = args.output.resolve()/'working-root.hfs'
        if disk.exists() or disk.is_symlink():
            p.error('working root already exists; choose a new output directory')
        subprocess.run(['cp', '--reflink=auto', '--sparse=always', '--', str(args.disk.resolve()), str(disk)], check=True)
        # Frozen inputs are deliberately 0444. The independent working copy
        # needs owner write permission for HFS journal replay and daemon state.
        disk.chmod(disk.stat().st_mode | stat.S_IWUSR)
    qemu = ROOT/'build/tools/llvm/usr/bin/qemu-system-aarch64'
    env = os.environ.copy()
    env['LD_LIBRARY_PATH'] = str(qemu.parent.parent/'lib/x86_64-linux-gnu')+':'+env.get('LD_LIBRARY_PATH', '')
    env['TMPDIR'] = str(args.output.resolve())
    report = {'passed': False, 'hardware_tested': False, 'apple_launchd_started': False,
              'input_disk_modified': False, 'working_disk': str(disk), 'read_only': args.read_only,
              'temporary_snapshot': args.snapshot,
              'image_sha256': hashlib.sha256(args.image.read_bytes()).hexdigest(),
              'requested_cpus': args.cpus, 'entry_el': args.entry_el,
              'ram': args.ram or ('16G' if args.high_ram else '512M')}
    virtualization='on,secure=on' if args.firmware else 'on' if args.entry_el==2 else 'off'
    command = [str(qemu), '-machine', 'virt,gic-version=3,virtualization='+virtualization, '-cpu', 'max',
               '-m', report['ram'], '-smp', str(args.cpus), '-display', 'none', '-monitor', 'none',
               '-serial', 'stdio', '-nic', 'none', '-no-reboot',
               '-global', 'virtio-mmio.force-legacy=false',
               '-drive', f'file={disk},if=none,id=iosroot,format=raw,readonly={"on" if args.read_only else "off"}',
               '-device', 'virtio-blk-device,drive=iosroot']
    if args.snapshot:
        command += ['-snapshot']
    if args.firmware:
        command += ['-bios', str(args.firmware.resolve()), '-device',
                    f'loader,file={args.image.resolve()},addr=0x40200000,force-raw=on']
    else:
        command += ['-kernel', str(args.image.resolve())]
    if args.entry_fault:
        command += ['-append','xnu-entry-fault']
    qmp_path=args.output.resolve()/'qmp.sock'
    if args.gdb:
        gdb_path=args.output.resolve()/'gdb.sock'
        gdb_path.unlink(missing_ok=True)
        command += ['-gdb',f'unix:{gdb_path},server=on,wait=off']
    if args.framebuffer or args.expect_system_action:
        qmp_path.unlink(missing_ok=True)
        command += ['-qmp',f'unix:{qmp_path},server=on,wait=off']
    output = bytearray()
    beats = []
    fault_pattern=rb'trace-stage=0x00000000000000ff EL=1 ESR=(0x[0-9a-f]+) ELR=(0x[0-9a-f]+) FAR=(0x[0-9a-f]+)\r+\n'
    with (args.output/'kernel.log').open('wb') as log, subprocess.Popen(
            command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env) as proc:
        try:
            started = time.monotonic()
            deadline = started+args.seconds
            confirmed = False
            wire=None
            qmp_socket=None
            captures=0
            events=[]
            next_capture=started+15
            def qmp(name,arguments=None):
                wire.write((json.dumps({'execute':name,'arguments':arguments or {}})+'\n').encode())
                while True:
                    reply=json.loads(wire.readline())
                    if 'event' in reply:events.append(reply)
                    if 'error' in reply:raise ValueError(reply['error'])
                    if 'return' in reply:return reply['return']
            while time.monotonic() < deadline:
                if proc.poll() is not None:
                    break
                if select.select([proc.stdout], [], [], .1)[0]:
                    chunk = os.read(proc.stdout.fileno(), 8192)
                    if not chunk:
                        break
                    log.write(chunk); log.flush(); output.extend(chunk)
                if len(output)>2*1024*1024:
                    raise ValueError('guest console exceeded diagnostic limit')
                if not confirmed and b'Volume +/-: select | Power: boot\r\n' in output:
                    proc.stdin.write(b'\r'); proc.stdin.flush(); confirmed = True
                if (args.framebuffer or args.expect_system_action) and confirmed:
                    if wire is None:
                        qmp_socket=socket.socket(socket.AF_UNIX)
                        qmp_socket.settimeout(5);qmp_socket.connect(str(qmp_path))
                        wire=qmp_socket.makefile('rwb',buffering=0)
                        if 'QMP' not in json.loads(wire.readline()):raise ValueError('missing QMP greeting')
                        qmp('qmp_capabilities')
                    if args.framebuffer and time.monotonic()>=next_capture:
                        qmp('stop')
                        dump=args.output.resolve()/('frame-%02d.bgra'%captures)
                        qmp('pmemsave',{'val':0x5d002000,'size':1220*2712*4,'filename':str(dump)})
                        qmp('cont');captures+=1;next_capture=time.monotonic()+15
                count = len(re.findall(rb'Yukino init: timer sleep returned\r+\n', output))
                if count>len(beats):
                    beats.append(time.monotonic())
                if b'MACH Reboot' in output:
                    if args.panic_hold:
                        if wire is not None:qmp('stop')
                        (args.output/'panic-held.json').write_text(json.dumps(
                            {'gdb_socket':str(gdb_path),'hold_seconds':args.panic_hold})+'\n')
                        until=time.monotonic()+args.panic_hold
                        while proc.poll() is None and time.monotonic()<until:time.sleep(.1)
                    break
                if len(beats)>=2 and not args.observe:
                    break
                if args.entry_fault and re.search(fault_pattern,output):
                    break
            report['native_block_root_mounted'] = b'BSD root: yukino0' in output and b'hfs: mounted YukinoRoot' in output
            report['apple_dyld_started'] = b'hello from launchd.1' in output
            report['apple_launchd_started'] = (b'com.apple.xpc.launchd|' in output and
                                                b'Darwin Bootstrapper Version' in output and
                                                b'(system) <Notice>: created' in output)
            report['shared_cache_parts_attempted'] = len(set(re.findall(
                rb"map\([^\r\n]*:'(dyld_shared_cache_arm64[^']*)'\)", output)))
            mapped = re.search(rb'launchd shared cache mapped files=(\d+)', output)
            if mapped:
                report['shared_cache_parts_mapped'] = int(mapped[1])
            # Panic's parallel console paths can interleave identical bytes.
            report['kernel_panicked'] = bool(re.search(rb'p+a+n+i+c+\(+c+p+u+', output))
            report['guest_rebooted'] = b'MACH Reboot' in output
            report['observed_seconds'] = round(time.monotonic()-started, 3)
            report['apple_early_boot_complete'] = b'Early boot complete. Continuing system boot.' in output
            report['journal_flush_errors'] = len(re.findall(rb'flushing fs disk buffer returned', output))
            report['ios_frame_presented'] = b'first iOS display frame presented' in output
            report['framebuffer_captures'] = captures
            report['smp_online_verified'] = f'XNU SMP online={args.cpus}/{args.cpus}'.encode() in output
            report['scheduler_all_cpus_verified'] = f'XNU scheduler visited={args.cpus}/{args.cpus}'.encode() in output
            report['entry_el_verified']=f'real-kernel probe EL{args.entry_el}\r\n'.encode() in output
            report['poisoned_el2_fixture']=b'cold EL2 fixture: poisoned virtual identity/timer/GIC' in output
            if not report['entry_el_verified'] or (args.entry_el==2 and args.cpus>1 and
                                                  not report['poisoned_el2_fixture']):
                raise ValueError('entry EL/EL2 regression fixture mismatch; see kernel.log')
            ram = re.search(rb'RAM usable=(\d+) MiB span=(\d+) MiB ranges=(\d+)', output)
            if ram:
                report['usable_ram_mib'], report['ram_span_mib'], report['usable_ranges'] = map(int, ram.groups())
            if not args.entry_fault and args.cpus>1 and args.ram in ('12G','16G'):
                capacity = int(args.ram[:-1])*1024
                if not ram or not capacity-512 < report['usable_ram_mib'] <= report['ram_span_mib'] <= capacity:
                    raise ValueError('full RAM/capacity clamp checks failed; see kernel.log')
            if args.entry_fault:
                fault=re.search(fault_pattern,output)
                entry=re.search(rb'XNU entry=(0x[0-9a-f]+)',output)
                report['el1_fault_report_verified']=(
                    fault is not None and entry is not None and
                    int(fault[1],16)>>26==0 and int(fault[2],16)==int(entry[1],16) and
                    not report['kernel_panicked'] and not report['guest_rebooted'] and
                    b'Darwin Kernel Version' not in output)
                if not report['el1_fault_report_verified']:
                    raise ValueError('invalid EL1 instruction was not reported; see kernel.log')
                report['passed']=True
                print('Physical EL1 fault report passed; XNU/userland deliberately not started')
            elif args.expect_system_action:
                if proc.poll() is not None and wire is not None:
                    while True:
                        line=wire.readline()
                        if not line:break
                        event=json.loads(line)
                        if 'event' in event:events.append(event)
                action=args.expect_system_action
                expected='guest-reset' if action=='reset' else 'guest-shutdown'
                report['qmp_events']=events
                report['qemu_returncode']=proc.poll()
                report['firmware_system_action']=action
                report['firmware_system_action_verified']=(proc.poll()==0 and not report['kernel_panicked'] and
                    f'PSCI system {action} requested'.encode() in output and
                    any(e.get('event')=='SHUTDOWN' and e.get('data',{}).get('reason')==expected for e in events))
                if not report['firmware_system_action_verified']:
                    raise ValueError('native PSCI system action did not reach QEMU; see kernel.log')
                report['passed']=True
            elif args.observe:
                report['observation_only'] = True
                print('Captured native block-root/userland diagnostics; see kernel.log')
            else:
                if (not report['native_block_root_mounted'] or report['kernel_panicked'] or len(beats)<2 or
                        (args.cpus>1 and (not report['smp_online_verified'] or not report['scheduler_all_cpus_verified'])) or
                        b'Yukino init: EL0 PID 1 console ready' not in output):
                    raise ValueError('native disk PID 1 did not complete; see kernel.log')
                if args.expect_write and b'Yukino init: native block write/read/fullsync passed' not in output:
                    raise ValueError('native write/fullsync test marker missing')
                report['native_write_fullsync_verified'] = args.expect_write
                interval = beats[1]-beats[0]
                if not 4<=interval<=8:
                    raise ValueError('native timer did not block for five seconds')
                report.update(passed=True, el0_pid1_console_verified=True, select_interval_seconds=interval)
                print('Native HFS block root booted EL0 PID 1 and two real timer sleeps')
        finally:
            if args.framebuffer and 'wire' in locals() and wire is not None:
                wire.close();qmp_socket.close()
            proc.terminate()
            try:
                tail, _ = proc.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill(); tail, _ = proc.communicate()
            log.write(tail)
            (args.output/'validation.json').write_text(json.dumps(report, indent=2)+'\n')


if __name__ == '__main__':
    main()
