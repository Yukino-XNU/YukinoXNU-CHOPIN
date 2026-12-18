#!/usr/bin/env python3
"""Run real XNU to its current explicit dependency boundary; never flash a phone."""
import argparse
from xnu_boundary import STOP_MARKER, STOP_REASON, validate_boundary
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import time

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "out/xnu/linux-smoke"


def exercise(qemu, env, image, payload, level, cpu, embedded=False, invalid_bundle=False):
    label = f"el{level}-" + ("real-kernel" if cpu == "max" else "no-entropy")
    if payload is None: label += "-no-initrd"
    if invalid_bundle: label += "-bad-bundle"
    output = bytearray()
    command = [qemu, "-machine", f"virt,gic-version=3,virtualization={'on' if level == 2 else 'off'}",
               "-cpu", cpu, "-m", "512M", "-smp", "1", "-display", "none", "-monitor", "none",
               "-serial", "stdio", "-nic", "none", "-no-reboot", "-kernel", str(image)]
    if payload is not None: command += ["-initrd", str(payload)]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, env=env) as proc:
        def until(marker):
            deadline = time.monotonic() + 15
            while marker not in output:
                if time.monotonic() > deadline or proc.poll() is not None:
                    raise ValueError(f"{label}: missing {marker!r}; see {OUT / (label + '.log')}")
                if len(output) > 256 * 1024:
                    raise ValueError(f"{label}: excessive console output")
                if select.select([proc.stdout], [], [], .1)[0]:
                    data = os.read(proc.stdout.fileno(), 4096)
                    if not data:
                        raise ValueError(f"{label}: unexpected EOF")
                    output.extend(data)
        try:
            until(b"probe XNU source=embedded\r\n" if embedded else b"probe XNU source=initrd\r\n")
            if cpu != "max":
                until(b"real-kernel probe blocked: hardware entropy unavailable\r\n")
                if b"entering XNU" in output or b"[ready]" in output:
                    raise ValueError("unsupported entropy exposed a ready kernel")
                return {"entropy_refusal_passed": True, "kernel_entered": False}
            if invalid_bundle:
                until(b"real-kernel probe blocked: XNU payload container unsupported")
                if b"entering XNU" in output or b"[ready]" in output:
                    raise ValueError("invalid embedded payload fell back to the valid initrd")
                return {"invalid_bundle_refused": True, "kernel_entered": False}
            until(b"Volume +/-: select | Power: boot\r\n")
            if b"entering XNU" in output or b"real XNU prepared before menu" not in output:
                raise ValueError("kernel entry preceded preparation or confirmation")
            proc.stdin.write(b"\r"); proc.stdin.flush()
            # Early boot reaches real native platform/CPU registration. Full
            # RAM-root/EL0 progress has its own test; any panic here is a failure.
            until(STOP_MARKER)
            validate_boundary(output)
            expected = (f"real-kernel probe EL{level}".encode(), b"Darwin Kernel Version 22.6.0:",
                        b"VM bootstrap done:", b"Firehose configured:", b"standard timeslicing quantum",
                        b"iBoot version: YukinoXNU",
                        b"YukinoXNU: XNU Group1 timer IRQ selftest PASS delivered>=3",
                        b"YukinoXNU: hardware random bootstrap ready (RNDRRS; corecrypto absent)")
            if (not all(marker in output for marker in expected) or b"Kernel data abort" in output or
                    b"panic(cpu" in output):
                raise ValueError("real kernel did not pass the expected initialization checkpoints")
            return {"kernel_entered": True, "vm_bootstrap_passed": True,
                    "group1_timer_irq_passed": True,
                    "hardware_random_bootstrap_passed": True,
                    "stop_reason": STOP_REASON, "trust_cache_unavailable_handled": True, "kernel_boot_completed": False}
        finally:
            proc.terminate()
            try:
                tail, _ = proc.communicate(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill(); tail, _ = proc.communicate()
            output.extend(tail)
            (OUT / (label + ".log")).write_bytes(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--embedded", action="store_true", help="test bundled XNU against unrelated/missing Android initrd")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--kernel", type=Path, default=ROOT / "out/xnu/linux/kernel")
    args = parser.parse_args()
    global OUT
    if args.output: OUT = args.output.resolve()
    local = ROOT / "build/tools/llvm/usr/bin/qemu-system-aarch64"
    qemu = os.environ.get("QEMU") or shutil.which("qemu-system-aarch64") or (str(local) if local.is_file() else None)
    if not qemu:
        parser.error("qemu-system-aarch64 required")
    env = os.environ.copy()
    if Path(qemu) == local:
        env["LD_LIBRARY_PATH"] = str(local.parent.parent / "lib/x86_64-linux-gnu") + ":" + env.get("LD_LIBRARY_PATH", "")
    OUT.mkdir(parents=True, exist_ok=True)
    kernel = args.kernel
    spec = importlib.util.spec_from_file_location("pack_xnu", ROOT / "build/pack-xnu.py")
    packer = importlib.util.module_from_spec(spec); spec.loader.exec_module(packer)
    payload = OUT / "payload.bin"
    payload.write_bytes(packer.pack(kernel.read_bytes(), command_line="-v serial=3 debug=0x8 keepsyms=1 -noprogress yukino-irq-test=1"))
    initrd = payload
    if args.embedded:
        from boot_image import empty_ramdisk
        initrd = OUT / "android-initrd.gz"
        initrd.write_bytes(empty_ramdisk())
    report = {"passed": False, "hardware_tested": False, "ios_booted": False,
              "scope": "early initialization and explicit missing-dependency boundary",
              "kernel_boot_completed": False,
              "source": "embedded with unrelated/missing initrd" if args.embedded else "initrd",
              "probe_sha256": hashlib.sha256(args.image.read_bytes()).hexdigest(),
              "payload_sha256": hashlib.sha256(payload.read_bytes()).hexdigest(),
              "kernel_sha256": hashlib.sha256(kernel.read_bytes()).hexdigest(), "cases": {}}
    try:
        for level in (1, 2):
            for cpu in ("max", "cortex-a57"):
                label = f"el{level}-" + ("real-kernel" if cpu == "max" else "no-entropy")
                report["cases"][label] = exercise(qemu, env, args.image.resolve(), initrd, level, cpu, args.embedded)
                print(f"{label}: expected early-boot boundary verified", flush=True)
        if args.embedded:
            report["cases"]["el1-real-kernel-no-initrd"] = exercise(qemu, env, args.image.resolve(), None, 1, "max", True)
            print("el1-real-kernel-no-initrd: embedded payload verified", flush=True)
            # Damage only the known complete test packet, not a guessed offset.
            # A valid initrd is deliberately present: corruption must not select it.
            data = args.image.read_bytes(); packet = payload.read_bytes()
            if data.count(packet) != 1: raise ValueError("Image does not contain the exact test payload once")
            at = data.index(packet)
            corrupt = OUT / "invalid-bundle.bin"
            corrupt.write_bytes(data[:at] + b"CORRUPT!" + data[at + 8:])
            report["cases"]["el1-bad-bundle"] = exercise(qemu, env, corrupt.resolve(), payload, 1, "max", True, True)
            print("el1-bad-bundle: refused despite a valid initrd", flush=True)
        report["passed"] = True
    finally:
        (OUT / "validation.json").write_text(json.dumps(report, indent=2) + "\n")
    print("Real XNU reached native platform/CPU registration; RAM-root PID 1 has a separate test. Image4/AMFI remain unavailable.")


if __name__ == "__main__":
    main()
