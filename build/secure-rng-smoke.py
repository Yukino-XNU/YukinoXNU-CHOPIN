#!/usr/bin/env python3
"""QEMU-only SMC32/64 transport tests. Deterministic responses are not entropy."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import time

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--el2-firmware", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parent.parent
    local = root / "build/tools/llvm/usr/bin/qemu-system-aarch64"
    qemu = os.environ.get("QEMU") or shutil.which("qemu-system-aarch64") or str(local)
    env = os.environ.copy()
    if Path(qemu) == local:
        env["LD_LIBRARY_PATH"] = str(local.parent.parent / "lib/x86_64-linux-gnu") + ":" + env.get("LD_LIBRARY_PATH", "")
    args.output.mkdir(parents=True, exist_ok=True)
    report = {"passed": False, "hardware_tested": False, "entropy_verified": False,
              "scope": "NS-EL1/EL2 SMC32/64 ABI, seed transport, register preservation and deterministic protocol failures",
              "image_sha256": hashlib.sha256(args.image.read_bytes()).hexdigest(), "cases": []}
    try:
        for level, firmware in ((1, args.firmware), (2, args.el2_firmware)):
            label = f"ns-el{level}"
            cmd = [qemu, "-machine", "virt,gic-version=3,virtualization=on,secure=on",
                   "-cpu", "cortex-a57", "-m", "128M", "-display", "none", "-monitor", "none",
                   "-serial", "stdio", "-nic", "none", "-no-reboot"]
            cmd += ["-bios", str(firmware.resolve()), "-device",
                    f"loader,file={args.image.resolve()},addr=0x40200000,force-raw=on"]
            output = bytearray()
            marker = b"SMC32 fixture PASS"
            with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env) as proc:
                try:
                    deadline = time.monotonic() + 10
                    while marker not in output:
                        if proc.poll() is not None or time.monotonic() > deadline:
                            raise ValueError(f"{label}: expected result missing")
                        if select.select([proc.stdout], [], [], .1)[0]:
                            output.extend(os.read(proc.stdout.fileno(), 4096))
                        if b"FAILED" in output or b"YukinoXNU: exception" in output or len(output) > 65536:
                            raise ValueError(f"{label}: unexpected failure")
                    if (b"SMC64 fixture PASS" not in output or
                            b"firmware seed transport PASS" not in output or
                            f"SMC fixture NS-EL{level}\r\n".encode() not in output):
                        raise ValueError(f"{label}: ABI/seed result or entry level missing")
                    report["cases"].append({"label": label, "passed": True,
                        "firmware_sha256": hashlib.sha256(firmware.read_bytes()).hexdigest()})
                    print(label + ": PASS (transport only)", flush=True)
                finally:
                    proc.terminate()
                    try: tail, _ = proc.communicate(timeout=2)
                    except subprocess.TimeoutExpired:
                        proc.kill(); tail, _ = proc.communicate()
                    (args.output / (label + ".log")).write_bytes(output + tail)
        report["passed"] = True
    finally:
        (args.output / "validation.json").write_text(json.dumps(report, indent=2) + "\n")

if __name__ == "__main__":
    main()
