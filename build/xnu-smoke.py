#!/usr/bin/env python3
"""Verify the real lk XNU preparation/CPU_OFF/menu/EL1 handoff with a synthetic kernel."""
import argparse
import os
from pathlib import Path
import select
import shutil
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parent.parent
    local = root / "build/tools/llvm/usr/bin/qemu-system-aarch64"
    qemu = os.environ.get("QEMU") or shutil.which("qemu-system-aarch64")
    if not qemu and local.is_file():
        qemu = str(local)
    if not qemu:
        parser.error("qemu-system-aarch64 required")
    env = os.environ.copy()
    if Path(qemu) == local:
        env["LD_LIBRARY_PATH"] = str(root / "build/tools/llvm/usr/lib/x86_64-linux-gnu") + ":" + env.get("LD_LIBRARY_PATH", "")
    for level, virtualization in ((1, "off"), (2, "on")):
        for mode in ("normal", "deny-affinity", "single-cpu", "single-cpu-bad", "single-cpu-duplicate"):
            deny = mode == "deny-affinity"
            label = f"xnu-flow-el{level}-" + mode
            command = [qemu, "-machine", f"virt,virtualization={virtualization}", "-cpu", "max",
                       "-m", "128M", "-smp", "8", "-display", "none", "-monitor", "none",
                       "-serial", "stdio", "-nic", "none", "-kernel", str(args.image.resolve())]
            if mode != "normal":
                command.extend(["-append", mode])
            output = bytearray()
            with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, env=env) as proc:
                def until(marker):
                    deadline = time.monotonic() + 8
                    while marker not in output:
                        remaining = deadline - time.monotonic()
                        if remaining <= 0 or proc.poll() is not None:
                            raise ValueError(f"{label} missing {marker!r}: {output.decode(errors='replace')}")
                        if select.select([proc.stdout], [], [], remaining)[0]:
                            chunk = os.read(proc.stdout.fileno(), 4096)
                            if not chunk:
                                raise ValueError("unexpected QEMU EOF")
                            output.extend(chunk)
                        if b"FAILED" in output:
                            raise ValueError(output.decode(errors="replace"))
                try:
                    if mode in ("single-cpu-bad", "single-cpu-duplicate"):
                        until(b"single-CPU command rejected before CPU_OFF\r\n")
                        if b"[ready]" in output or b"entering XNU" in output:
                            raise ValueError("invalid CPU options exposed a ready handoff")
                        print(f"QEMU {label}: invalid CPU options refused")
                        continue
                    until(b"Volume +/-: select | Power: boot\r\n")
                    if deny:
                        if b"unconfirmed CPU_OFF blocked before menu" not in output or b"[ready]" in output:
                            raise ValueError("unconfirmed CPU_OFF exposed a ready menu")
                    else:
                        if b"XNU flow prepared before menu on CPU1" not in output or b"[ready]" not in output:
                            raise ValueError("preparation/CPU_OFF did not precede menu")
                    if b"entering XNU" in output:
                        raise ValueError("handoff occurred before user confirmation")
                    proc.stdin.write(b"\r"); proc.stdin.flush()
                    if deny:
                        until(b"cannot boot: XNU CPU_OFF not confirmed; boot blocked\r\n")
                        if b"entering XNU" in output:
                            raise ValueError("failed quiescence entered the image")
                    else:
                        until(b"XNU flow checks passed\r\n")
                        if b"XNU CPU_OFF confirmed 7/7 including original entry CPU" not in output:
                            raise ValueError("original entry CPU was not powered off")
                finally:
                    proc.terminate()
                    try:
                        tail, _ = proc.communicate(timeout=3)
                    except subprocess.TimeoutExpired:
                        proc.kill(); tail, _ = proc.communicate()
                    output.extend(tail)
                    args.image.with_name(label + ".log").write_bytes(output)
            print(f"QEMU {label}: {'unconfirmed OFF rejection' if deny else 'ADT, boot_args, RAMDisk, 7 CPU_OFF and EL1 entry'} passed")


if __name__ == "__main__":
    main()
