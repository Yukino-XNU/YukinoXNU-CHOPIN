#!/usr/bin/env python3
"""Verify the minimal lk entry under QEMU at both EL1 and EL2."""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import tempfile


def snapshot(qmp_path, destination, image, framebuffer=None):
    # These addresses describe QEMU virt's arm64 -kernel loader, never corot.
    data = image.read_bytes()
    text_offset, size = struct.unpack_from("<QQ", data, 8)
    if size != len(data) or size > 0x100000 or text_offset != 0x80000:
        raise ValueError("unexpected QEMU test Image layout")
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as connection:
        connection.settimeout(3)
        connection.connect(str(qmp_path))
        with connection.makefile("rwb", buffering=0) as stream:
            greeting = json.loads(stream.readline())
            if "QMP" not in greeting: raise ValueError("missing QMP greeting")

            def execute(command, arguments=None):
                stream.write((json.dumps({"execute": command, "arguments": arguments or {}}) + "\n").encode())
                while True:
                    response = json.loads(stream.readline())
                    if "error" in response: raise ValueError(str(response["error"]))
                    if "return" in response: return response["return"]

            execute("qmp_capabilities")
            execute("stop")
            execute("pmemsave", {"val": 0x40000000 + text_offset, "size": size,
                                "filename": str(destination.resolve())})
            if framebuffer:
                # Synthetic simplefb_test fixture, independent of phone addresses.
                execute("pmemsave", {"val": 0x47000000, "size": 1296 * 128,
                                    "filename": str(framebuffer.resolve())})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--debug", action="store_true", help="require the debug RAM layout and trace")
    parser.add_argument("--exception", action="store_true", help="test the isolated BRK fixture")
    parser.add_argument("--smp", action="store_true", help="test eight PSCI targets and private CPU contexts")
    parser.add_argument("--handoff", action="store_true", help="test production init/console on a secondary CPU")
    parser.add_argument("--cpus", type=int, default=1, help="physical QEMU CPUs (eight targets in the SMP fixture)")
    parser.add_argument("--framebuffer", action="store_true", help="test the synthetic RAM framebuffer")
    parser.add_argument("--reject-framebuffer", action="store_true", help="test refusal of the overlapping fixture")
    parser.add_argument("--dtb", type=Path, help="QEMU-only DTB fixture")
    parser.add_argument("--xnu-payload", type=Path, help="synthetic raw Mach-O initrd for the production preparation path")
    args = parser.parse_args()
    if args.xnu_payload and (args.smp or args.exception or args.handoff or args.framebuffer or args.reject_framebuffer or args.dtb):
        parser.error("--xnu-payload is an independent production-main fixture")
    if args.smp and (args.exception or args.framebuffer or args.reject_framebuffer or args.dtb or args.handoff):
        parser.error("--smp is an independent fixture")
    if args.handoff and (args.cpus != 8 or not args.framebuffer):
        parser.error("--handoff requires --cpus 8 --framebuffer --dtb")
    if args.cpus < 1 or args.cpus > 8 or (not args.smp and not args.handoff and args.cpus != 1):
        parser.error("--cpus must be 1..8 and requires --smp when greater than one")
    if args.framebuffer and (not args.dtb or args.exception):
        parser.error("--framebuffer requires --dtb and cannot be combined with --exception")
    if args.reject_framebuffer and (not args.dtb or args.exception or args.framebuffer):
        parser.error("--reject-framebuffer requires --dtb and no other fixture mode")
    root = Path(__file__).resolve().parent.parent
    local = root / "build/tools/llvm/usr/bin/qemu-system-aarch64"
    qemu = os.environ.get("QEMU") or shutil.which("qemu-system-aarch64")
    if not qemu and local.exists():
        qemu = str(local)
    if not qemu:
        parser.exit(1, "qemu-system-aarch64 required for smoke tests; set QEMU to its path\n")
    environment = os.environ.copy()
    if Path(qemu) == local:
        libraries = str(root / "build/tools/llvm/usr/lib/x86_64-linux-gnu")
        environment["LD_LIBRARY_PATH"] = libraries + ":" + environment.get("LD_LIBRARY_PATH", "")
    spec = importlib.util.spec_from_file_location("read_log", root / "build/read-log.py")
    decoder = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(decoder)
    prefix = ("xnu-payload" if args.xnu_payload else "handoff" if args.handoff else f"smp{args.cpus}" if args.smp else "exception" if args.exception else "simplefb" if args.framebuffer else
              "overlap" if args.reject_framebuffer else "smoke")
    for level, virt in ((1, "off"), (2, "on")):
        dump = args.image.parent / f"{prefix}-el{level}.ram"
        framebuffer = args.image.parent / f"{prefix}-el{level}.fb" if args.framebuffer else None
        scratch = root / "out/qmp"
        scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="lk-qmp-", dir=scratch) as temporary:
            qmp_path = Path(temporary) / "qmp.sock"
            command = [qemu, "-machine", f"virt,virtualization={virt}",
                       "-cpu", "cortex-a57", "-m", "128M", "-smp", str(args.cpus),
                       "-display", "none", "-monitor", "none", "-serial", "stdio",
                       "-qmp", f"unix:{qmp_path},server=on,wait=off",
                       "-nic", "none", "-kernel", str(args.image.resolve())]
            if args.dtb:
                command.extend(["-dtb", str(args.dtb.resolve())])
            if args.xnu_payload:
                command.extend(["-initrd", str(args.xnu_payload.resolve())])
            proc = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    env=environment)
            error = None
            try:
                try:
                    proc.communicate(timeout=3)
                    raise ValueError("QEMU exited before the RAM snapshot")
                except subprocess.TimeoutExpired:
                    snapshot(qmp_path, dump, args.image, framebuffer)
            except (OSError, ValueError, struct.error) as failure:
                error = failure
            finally:
                proc.terminate()
                try:
                    output, _ = proc.communicate(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    output, _ = proc.communicate()
                (args.image.parent / f"{prefix}-el{level}.log").write_bytes(output)
            if error:
                parser.exit(1, f"EL{level} snapshot failed: {error}\n")
        try:
            record = decoder.decode(dump.read_bytes())
            if dump.read_bytes()[:64] != args.image.read_bytes()[:64]:
                raise ValueError("guest Image header was overwritten")
            if args.debug and record["capacity"] != 16384:
                raise ValueError("debug RAM log capacity not selected")
            if record["dropped"]: raise ValueError("RAM log overflowed")
            text = record["text"]
            if args.smp:
                expected = (f"YukinoXNU: SMP fixture EL{level}",
                            f"YukinoXNU: SMP online={args.cpus}/8 selftest={args.cpus}/8",
                            "YukinoXNU: SMP main handoff checks passed",
                            "YukinoXNU: SMP fixture checks passed")
                expected += tuple(f"YukinoXNU: cpu{i} Cortex-A57 MPIDR=" for i in range(8) if 7 - i < args.cpus)
                if text.count(" test=pass\n") != args.cpus or "FAILED" in text or " test=FAIL" in text:
                    raise ValueError("incorrect per-core acknowledgments/selftest")
                if args.cpus < 8 and text.count("CPU_ON=0xfffffffffffffffe state=1") != 8 - args.cpus:
                    raise ValueError("unavailable CPUs were not reported as PSCI INVALID_PARAMETERS")
                serial_text = "".join(line for line in text.splitlines(keepends=True)
                                      if not line.startswith("YukinoXNU: debug "))
            elif args.exception:
                expected = (f"YukinoXNU: exception fixture EL{level}",
                            "YukinoXNU: optional probe recovery passed",
                            "YukinoXNU: exception esr=0x00000000f2000123 elr=0x")
                serial_text = text.split("YukinoXNU: exception esr=", 1)[0]
            else:
                if not text.startswith("YukinoXNU Booted\n"):
                    raise ValueError("boot banner is not the first log line")
                expected = ("YukinoXNU Booted", f"YukinoXNU: entered at EL{level}", "YukinoXNU: bootloader FDT validated",
                            "YukinoXNU: platform=qemu name=virt",
                            "YukinoXNU: entry CPU Cortex-A57 affinity=",
                            "YukinoXNU: main CPU Cortex-A57 affinity=",
                            "YukinoXNU boot menu", "XNU [unavailable]",
                            "YukinoXNU: physical RAM (hardware)=unknown",
                            "YukinoXNU: cache I=on D=off MMU=off")
                if args.xnu_payload:
                    expected += ("XNU loaded; hardware RAM size unavailable",)
                    # Match the diagnostic record, not a copy of the magic in
                    # code. ABI offsets are independent of host pointer width.
                    records = []
                    data = dump.read_bytes()
                    for offset in range(0, len(data) - 199, 8):
                        if struct.unpack_from("<Q", data, offset)[0] != 0x4c4b424f4f543031:
                            continue
                        fields = struct.unpack_from("<25Q", data, offset)
                        if fields[8] == 0x40080000 and fields[1] == 4:
                            records.append(fields)
                    if len(records) != 1:
                        raise ValueError("missing production menu boot status")
                    fields = records[0]
                    if fields[17] or not fields[22] or fields[23] != 16384 or fields[22] & (0x2000000 - 1):
                        raise ValueError("production preparation did not claim the image")
                    if fields[15] <= fields[22] < fields[16]:
                        raise ValueError("XNU load overwrote its initrd source")
                else:
                    expected += ("XNU kernel payload missing",)
                if args.handoff:
                    expected += ("YukinoXNU: bulk fill bounds passed",
                                 "YukinoXNU: entry CPU Cortex-A57 affinity=0x0000000000000000",
                                 "YukinoXNU: main CPU Cortex-A57 affinity=0x0000000000000001",
                                 "YukinoXNU: CPU cores (DSU)=8 PEs=8", "YukinoXNU: SMP online=8/8 selftest=8/8")
                else:
                    expected += ("YukinoXNU: CPU cores (hardware)=unknown",)
                if args.debug: expected += ("YukinoXNU: debug menu.stage=",)
                serial_text = "".join(line for line in text.splitlines(keepends=True)
                                      if not line.startswith("YukinoXNU: debug "))
                if args.framebuffer:
                    expected += ("YukinoXNU: simplefb console attached", "YukinoXNU: console us: draw=",
                                 "YukinoXNU: console submits=0 first_frame_us=unobserved")
                    if text.find("YukinoXNU: main CPU ") >= text.find("YukinoXNU: bootloader FDT validated"):
                        raise ValueError("main CPU was not selected before FDT/console initialization")
                if args.reject_framebuffer:
                    expected += ("YukinoXNU: framebuffer description refused",)
                    if "YukinoXNU: simplefb console attached" in text:
                        raise ValueError("overlapping framebuffer was attached")
            if "CPU cores (FDT)" in text or "physical RAM (FDT)" in text:
                raise ValueError("hardware inventory fell back to FDT values")
            if any(line not in text for line in expected):
                raise ValueError("missing boot stages in RAM log")
            if not output.startswith(serial_text.replace("\n", "\r\n").encode()):
                raise ValueError("serial output and RAM log differ")
            if args.exception and b"YukinoXNU: exception esr=" in output:
                raise ValueError("exception handler unexpectedly used the console")
            if args.framebuffer:
                text_path = dump.with_suffix(".txt")
                expected_path = dump.with_suffix(".expected")
                # Debug events are RAM/pstore-only, including replay.
                rendered = "".join(line for line in text.splitlines(keepends=True)
                                   if not line.startswith("YukinoXNU: debug "))
                text_path.write_text(rendered)
                subprocess.run([str(root / "out/tests/simplefb_test"), "--render",
                                str(text_path), str(expected_path)], check=True, timeout=3)
                if framebuffer.read_bytes() != expected_path.read_bytes():
                    raise ValueError("guest framebuffer differs from rendered retained log")
            (args.image.parent / f"{prefix}-el{level}.json").write_text(json.dumps(record, indent=2) + "\n")
        except (OSError, ValueError) as error:
            parser.exit(1, f"EL{level} entry failed: {error}\n")
        mode = (f"SMP {args.cpus}/8" if args.smp else "exception" if args.exception else "simplefb" if args.framebuffer else
                "overlap refusal" if args.reject_framebuffer else "entry")
        print(f"QEMU EL{level}: {mode} and exported RAM log passed")


if __name__ == "__main__":
    main()
