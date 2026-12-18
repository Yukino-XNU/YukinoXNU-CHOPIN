#!/usr/bin/env python3
"""Exercise the real Mach-O SMC path using deterministic QEMU-only firmware."""
import argparse
from xnu_boundary import STOP_MARKER, STOP_REASON, validate_boundary
import hashlib
import json
import os
from pathlib import Path
import select
import re
import subprocess
import struct
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--high-ram", action="store_true", help="16 GiB QEMU RAM, kernel in a 4 GiB window above 4 GiB")
    parser.add_argument("--early-fault", action="store_true", help="QEMU only: BRK after the cold entry installs its physical vectors")
    parser.add_argument("--map-collision", action="store_true", help="QEMU only: corrupt a trace span to collide with the existing RAM mapping")
    parser.add_argument("--console-fault", action="store_true", help="QEMU only: BRK with the console's temporary kernel-VA vectors active")
    args = parser.parse_args()
    if args.early_fault and args.console_fault: parser.error("select one fault site")
    root = Path(__file__).resolve().parent.parent
    qemu = root / "build/tools/llvm/usr/bin/qemu-system-aarch64"
    env = os.environ.copy()
    env["LD_LIBRARY_PATH"] = str(qemu.parent.parent / "lib/x86_64-linux-gnu") + ":" + env.get("LD_LIBRARY_PATH", "")
    args.output.mkdir(parents=True, exist_ok=True)
    report = {"passed": False, "hardware_tested": False, "entropy_verified": False,
              "ios_booted": False, "scope": "real Mach-O SMC32, single CPU and Group1 timer protocol",
              "image_sha256": hashlib.sha256(args.image.read_bytes()).hexdigest()}
    output = bytearray()
    boot_image = args.image.resolve()
    if args.early_fault or args.console_fault:
        kernel_path = root / "out/xnu/linux/kernel"
        kernel = kernel_path.read_bytes()
        nm = root / "build/tools/llvm/usr/lib/llvm-18/bin/llvm-nm"
        symbols = subprocess.check_output([str(nm), str(kernel_path)], text=True)
        wanted = "_yukino_trace_fault_enter" if args.console_fault else "_start_first_cpu"
        values = [int(line.split()[0],16) for line in symbols.splitlines()
                  if len(line.split())==3 and line.split()[2]==wanted]
        if len(values)!=1: raise ValueError("cold-entry symbol missing")
        at=32; offset=None
        for _ in range(struct.unpack_from('<I',kernel,16)[0]):
            kind,length=struct.unpack_from('<II',kernel,at)
            if kind==0x19:
                va,_,fileoff,filesize=struct.unpack_from('<QQQQ',kernel,at+24)
                if va<=values[0]<va+filesize: offset=fileoff+values[0]-va
            at+=length
        if offset is None: raise ValueError("cold entry is not file backed")
        # Scope the instruction lookup to this pinned symbol. This cannot patch
        # a phone artifact: the modified Image is written under the test output.
        if args.console_fault:
            instructions = [struct.unpack_from('<I', kernel, i)[0] for i in range(offset, offset+256, 4)]
            function_end = next((i + 1 for i, instruction in enumerate(instructions) if instruction == 0xd65f03c0), len(instructions))
            instructions = instructions[:function_end]
            vb = [i for i, instruction in enumerate(instructions) if instruction & 0xffffffe0 == 0xd518c000]
            if len(vb) != 1: raise ValueError("temporary vector install missing")
            returns = [i for i in range(vb[0]+1, len(instructions)) if instructions[i] == 0xd65f03c0]
            if not returns: raise ValueError("temporary vector return missing")
            loads = [offset + returns[0]*4]
        else:
            matches=[i for i in range(offset,offset+768,4) if struct.unpack_from('<I',kernel,i)[0]==0xd518c000]
            loads=([i for i in range(matches[0]+4,matches[0]+32,4)
                    if struct.unpack_from('<I',kernel,i)[0]==0xf9400696] if len(matches)==1 else [])
            if len(loads)!=1:
                raise ValueError("unexpected cold-entry vector/load sequence")
        raw=boot_image.read_bytes()
        if raw.count(kernel)!=1: raise ValueError("exact bundled test kernel missing")
        pos=raw.index(kernel)+loads[0]
        raw=raw[:pos]+struct.pack('<I',0xd4200000|(0x4d<<5))+raw[pos+4:]
        boot_image=args.output.resolve()/"early-fault.bin"; boot_image.write_bytes(raw)
        report["fault_injection"]=("BRK #0x4d after temporary kernel-VA VBAR installation" if args.console_fault else "BRK #0x4d after physical VBAR installation") + "; test Image only"
    command = [os.environ.get("QEMU", str(qemu)), "-machine", "virt,gic-version=3,virtualization=on,secure=on",
               "-cpu", "max", "-m", "16G" if args.high_ram else "1G" if args.map_collision else "512M", "-smp", "1", "-display", "none", "-monitor", "none",
               "-serial", "stdio", "-nic", "none", "-no-reboot", "-bios", str(args.firmware.resolve()),
               "-device", f"loader,file={boot_image},addr=0x40200000,force-raw=on"]
    try:
        with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, env=env) as proc:
            def until(marker):
                deadline = time.monotonic() + 20
                while not (marker(output) if callable(marker) else marker in output):
                    if time.monotonic() > deadline or proc.poll() is not None or len(output) > 256 * 1024:
                        raise ValueError(f"missing {marker!r}; see firmware-kernel.log")
                    if select.select([proc.stdout], [], [], .1)[0]:
                        chunk = os.read(proc.stdout.fileno(), 4096)
                        if not chunk: raise ValueError("QEMU EOF")
                        output.extend(chunk)
            try:
                until(b"Volume +/-: select | Power: boot\r\n")
                if b"real XNU prepared before menu" not in output or b"entering XNU" in output:
                    raise ValueError("menu preparation order")
                proc.stdin.write(b"\r"); proc.stdin.flush()
                if args.early_fault or args.console_fault:
                    pattern=rb"trace-stage=0x00000000000000ff ESR=0x00000000f200004d ELR=0x([0-9a-f]{16}) FAR=0x([0-9a-f]{16})\r\n"
                    until(lambda data: re.search(pattern,data))
                    match=re.search(pattern,output)
                    report["fault_elr"]=match[1].decode()
                    report["fault_far"]=match[2].decode()
                    if args.high_ram and int(match[1],16)<0x100000000:
                        raise ValueError("high physical exception address was truncated")
                    if args.console_fault:
                        if int(match[1],16) < 0xffff000000000000: raise ValueError("temporary vector did not report a kernel-VA exception")
                        if b"trace-stage=0x000000000000000f" not in output: raise ValueError("console fault injected before TTBR1")
                        if b"trace-stage=0x0000000000000019" in output: raise ValueError("console exception continued")
                        report["kernel_va_exception_reported"] = True
                    elif b"trace-stage=0x0000000000000002" in output:
                        raise ValueError("bootstrap exception continued executing")
                    if b"Darwin Kernel Version" in output: raise ValueError("fault reached later startup")
                    report.update(passed=True, kernel_entered=True, early_fault_reported=True,
                                  kernel_boot_completed=False)
                    return
                until(STOP_MARKER)
                validate_boundary(output)
                for marker in (b"Darwin Kernel Version", b"firmware/RNDRRS; corecrypto absent",
                               b"XNU Group1 timer IRQ selftest PASS delivered>=3"):
                    if marker not in output: raise ValueError(f"missing {marker!r}")
                stages = [1,254] if args.map_collision else [1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,25]
                for stage in stages:
                    if f"trace-stage=0x{stage:016x}".encode() not in output:
                        raise ValueError(f"early stage {stage:x} missing")
                if b"trace-stage=0x00000000000000ff" in output:
                    raise ValueError("unexpected bootstrap exception")
                if args.map_collision:
                    if b"QEMU trace map-collision fixture" not in output or b"trace-stage=0x0000000000000003" in output:
                        raise ValueError("map collision failed to retire callbacks")
                    report["map_collision_refused"]=True
                if args.high_ram and b"QEMU high-RAM fixture" not in output:
                    raise ValueError("high RAM model was not selected")
                if b"Kernel data abort" in output or b"panic(cpu" in output:
                    raise ValueError("unexpected kernel failure")
                report.update(passed=True, kernel_entered=True,
                              stop_reason=STOP_REASON, trust_cache_unavailable_handled=True, kernel_boot_completed=False)
            finally:
                proc.terminate()
                try: tail, _ = proc.communicate(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill(); tail, _ = proc.communicate()
                output.extend(tail)
    finally:
        (args.output / "firmware-kernel.log").write_bytes(output)
        (args.output / "validation.json").write_text(json.dumps(report, indent=2) + "\n")
    print("Real XNU SMC32 and Group1 timer passed; deterministic fixture is not entropy certification")


if __name__ == "__main__":
    main()
