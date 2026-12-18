#!/usr/bin/env python3
"""Exercise a preloaded ARM64 fixture through the real QEMU UART menu."""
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
        command = [qemu, "-machine", f"virt,virtualization={virtualization}", "-cpu", "cortex-a57",
                   "-m", "128M", "-display", "none", "-monitor", "none", "-serial", "stdio",
                   "-nic", "none", "-kernel", str(args.image.resolve())]
        output = bytearray()
        with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, env=env) as proc:
            def until(marker):
                deadline = time.monotonic() + 8
                while marker not in output:
                    remaining = deadline - time.monotonic()
                    if remaining <= 0 or proc.poll() is not None:
                        raise ValueError(f"EL{level} missing {marker!r}")
                    if select.select([proc.stdout], [], [], remaining)[0]:
                        chunk = os.read(proc.stdout.fileno(), 4096)
                        if not chunk:
                            raise ValueError("unexpected QEMU EOF")
                        output.extend(chunk)
                    if b"FAILED" in output:
                        raise ValueError("guest fixture failed")
            try:
                until(b"Volume +/-: select | Power: boot\r\n")
                if b"kernel fixture prepared before menu\r\n" not in output:
                    raise ValueError("menu appeared before preparation")
                if output.index(b"prepared before menu") > output.index(b"YukinoXNU boot menu"):
                    raise ValueError("incorrect preparation order")
                proc.stdin.write(b"\r"); proc.stdin.flush()
                until(b"cannot boot: missing ADT\r\n")
                if b"prepared kernel fixture entered" in output:
                    raise ValueError("unavailable entry was executed")
                # ANSI down arrow and Enter exercise the real receive decoder.
                proc.stdin.write(b"\x1b[B\r"); proc.stdin.flush()
                until(b"menu fixture checks passed\r\n")
                if output.count(b"prepared kernel fixture entered\r\n") != 1:
                    raise ValueError("incorrect handoff count")
            finally:
                proc.terminate()
                try:
                    tail, _ = proc.communicate(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill(); tail, _ = proc.communicate()
                output.extend(tail)
                args.image.with_name(f"menu-el{level}.log").write_bytes(output)
        print(f"QEMU EL{level}: preloaded kernel, blocked entry and direct menu selection passed")


if __name__ == "__main__":
    main()
