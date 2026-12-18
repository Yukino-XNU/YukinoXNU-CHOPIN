#!/usr/bin/env python3
"""Verify real EL0 test PID 1 and blocking timer syscalls under QEMU."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import select
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--firmware', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--high-ram', action='store_true')
    parser.add_argument('--filesystem', choices=('mockfs', 'hfs'), default='mockfs')
    parser.add_argument('--expect-exec-refusal', action='store_true', help='negative fixture: require BAD_MACHO init rejection')
    parser.add_argument('--expect-dyld-cache-missing', action='store_true', help='Apple dyld fixture without its shared cache')
    args = parser.parse_args()
    if args.expect_exec_refusal and args.expect_dyld_cache_missing:
        parser.error('select one expected result')
    root = Path(__file__).resolve().parent.parent
    qemu = root / 'build/tools/llvm/usr/bin/qemu-system-aarch64'
    env = os.environ.copy()
    env['LD_LIBRARY_PATH'] = str(qemu.parent.parent / 'lib/x86_64-linux-gnu')+':'+env.get('LD_LIBRARY_PATH', '')
    args.output.mkdir(parents=True, exist_ok=True)
    report = {'passed': False, 'hardware_tested': False, 'apple_launchd_started': False,
              'image_sha256': hashlib.sha256(args.image.read_bytes()).hexdigest()}
    command = [str(qemu), '-machine', 'virt,gic-version=3,virtualization=on,secure=on',
               '-cpu', 'max', '-m', '16G' if args.high_ram else '512M', '-smp', '1',
               '-display', 'none', '-monitor', 'none', '-serial', 'stdio', '-nic', 'none',
               '-no-reboot', '-bios', str(args.firmware.resolve()), '-device',
               f'loader,file={args.image.resolve()},addr=0x40200000,force-raw=on']
    output = bytearray()
    heartbeat_times = []
    try:
        with (args.output / 'kernel.log').open('wb') as log, subprocess.Popen(
                command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env) as proc:
            try:
                deadline = time.monotonic()+(50 if args.expect_exec_refusal else 25)
                confirmed, previous = False, 0
                while len(heartbeat_times) < 2:
                    if time.monotonic() >= deadline or proc.poll() is not None or len(output) > 256*1024:
                        raise ValueError('PID 1 progress timed out; see kernel.log')
                    if select.select([proc.stdout], [], [], .1)[0]:
                        chunk = os.read(proc.stdout.fileno(), 4096)
                        if not chunk:
                            raise ValueError('QEMU EOF')
                        log.write(chunk); log.flush(); output.extend(chunk)
                    if not confirmed and b'Volume +/-: select | Power: boot\r\n' in output:
                        if b'entering XNU' in output:
                            raise ValueError('XNU entered before menu confirmation')
                        proc.stdin.write(b'\r'); proc.stdin.flush(); confirmed = True
                    if b'panic(cpu' in output or b'MACH Reboot' in output or b'Kernel data abort' in output:
                        # Preserve the complete diagnosis before terminating a failed guest.
                        end = time.monotonic()+2
                        while b'MACH Reboot' not in output and time.monotonic() < end:
                            if select.select([proc.stdout], [], [], .1)[0]:
                                chunk = os.read(proc.stdout.fileno(), 4096)
                                if not chunk:
                                    break
                                log.write(chunk); log.flush(); output.extend(chunk)
                        if args.expect_exec_refusal:
                            required = (b'BSD root: md0', b'load_init_program: attempting to load /sbin/launchd',
                                        b'unexpected SIGKILL of init', b'namespace 9 code 0x1', b'MACH Reboot')
                            if (not all(marker in output for marker in required) or b'Yukino init:' in output or
                                    b'Kernel data abort' in output):
                                raise ValueError('unexpected negative-fixture failure; see kernel.log')
                            if args.filesystem == 'hfs' and b'hfs: mounted YukinoRoot on device b(1, 0)' not in output:
                                raise ValueError('exec refusal did not occur on an HFS root')
                            report.update(passed=True, exec_refusal_verified=True, el0_pid1_console_verified=False,
                                          ram_root='md0/'+args.filesystem)
                            print('XNU refused the negative test executable before EL0 entry')
                            return
                        if args.expect_dyld_cache_missing:
                            required = (b'hfs: mounted YukinoRoot', b'platform binary policy registered (0)',
                                        b'hello from launchd.1', b'Library not loaded: /usr/lib/libSystem.B.dylib',
                                        b'no dyld cache', b'exit reason namespace 6 subcode 0x1', b'MACH Reboot')
                            if not all(marker in output for marker in required) or b'Kernel data abort' in output:
                                raise ValueError('unexpected Apple dyld failure; see kernel.log')
                            report.update(passed=True, apple_dyld_started=True, apple_launchd_started=False,
                                          expected_failure='shared cache deliberately omitted', ram_root='md0/hfs')
                            print('Apple dyld executed in EL0 and diagnosed the missing shared cache')
                            return
                        raise ValueError('kernel failed before stable PID 1; see kernel.log')
                    count = len(re.findall(rb'Yukino init: timer sleep returned\r+\n', output))
                    if count > previous:
                        heartbeat_times.append(time.monotonic()); previous = count
                if args.expect_exec_refusal:
                    raise ValueError('negative fixture unexpectedly executed')
                for marker in (b'Yukino init: EL0 PID 1 console ready', b'BSD root: md0',
                               b'Yukino init: pid_hibernate(-1) syscall returned without SIGSYS',
                               b'XNU cpu0 affinity=0x0 online, SGI delivered',
                               b'XNU scheduler visited=1/1',
                               b'XNU Group1 timer IRQ selftest PASS delivered>=3'):
                    if marker not in output:
                        raise ValueError(f'missing checkpoint {marker!r}')
                interval = heartbeat_times[1]-heartbeat_times[0]
                if args.filesystem == 'hfs' and b'hfs: mounted YukinoRoot on device b(1, 0)' not in output:
                    raise ValueError('native HFS did not mount the root device')
                if not 4 <= interval <= 8:
                    raise ValueError(f'EL0 select did not block for five seconds: {interval}')
                if args.high_ram and b'QEMU high-RAM fixture' not in output:
                    raise ValueError('high RAM fixture not active')
                report.update(passed=True, el0_pid1_console_verified=True, native_sgi_verified=True,
                              pid_hibernate_syscall_verified=True,
                              native_timer_verified=True, select_interval_seconds=interval,
                              ram_root='md0/'+args.filesystem, high_ram=args.high_ram)
            finally:
                proc.terminate()
                try:
                    tail, _ = proc.communicate(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill(); tail, _ = proc.communicate()
                log.write(tail)
    finally:
        (args.output / 'validation.json').write_text(json.dumps(report, indent=2)+'\n')
    print('EL0 PID 1 opened /dev/console and completed two real five-second sleeps')


if __name__ == '__main__':
    main()
