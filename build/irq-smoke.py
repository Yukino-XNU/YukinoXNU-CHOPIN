#!/usr/bin/env python3
"""Exercise the real Group 1 timer exception and restoration; no phone operations."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import time

ROOT = Path(__file__).resolve().parent.parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--firmware", type=Path, required=True, help="QEMU-only EL3 test firmware")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    local = ROOT / "build/tools/llvm/usr/bin/qemu-system-aarch64"
    qemu = os.environ.get("QEMU") or shutil.which("qemu-system-aarch64") or str(local)
    env = os.environ.copy()
    if Path(qemu) == local:
        env["LD_LIBRARY_PATH"] = str(local.parent.parent / "lib/x86_64-linux-gnu") + ":" + env.get("LD_LIBRARY_PATH", "")
    args.output.mkdir(parents=True, exist_ok=True)
    report = {"passed": False, "hardware_tested": False, "xnu_tested": False,
              "scope": "EL1 Group1 timer exception, restoration, permanent kernel setup, NS permissions and EL2 refusal",
              "image_sha256": hashlib.sha256(args.image.read_bytes()).hexdigest(),
              "firmware_sha256": hashlib.sha256(args.firmware.read_bytes()).hexdigest(), "cases": []}
    try:
        cases = ((1, "max", 1, False), (1, "max", 8, False),
                 (1, "cortex-a57", 1, False), (2, "max", 1, False), (1, "max", 1, True))
        for level, cpu, cores, secure in cases:
            label = f"el{level}-{cpu}-{cores}cpu" + ("-nonsecure" if secure else "")
            command = [qemu, "-machine", f"virt,gic-version=3,virtualization={'on' if level == 2 else 'off'}",
                       "-cpu", cpu, "-smp", str(cores), "-m", "512M", "-display", "none",
                       "-monitor", "none", "-serial", "stdio", "-nic", "none", "-no-reboot",
                       "-kernel", str(args.image.resolve())]
            if secure:
                machine = "virt,gic-version=3,virtualization=on,secure=on"
                command = [qemu, "-machine", machine, "-cpu", cpu, "-smp", "1", "-m", "512M",
                           "-display", "none", "-monitor", "none", "-serial", "stdio", "-nic", "none",
                           "-no-reboot", "-bios", str(args.firmware.resolve()),
                           "-device", f"loader,file={args.image.resolve()},addr=0x40200000,force-raw=on"]
            output = bytearray()
            marker = (b"IRQ fixture EL2 safely refused" if level == 2 else
                      b"IRQ fixture PASS intid=27 repeated=2 busy_refused=1 timeout_restored=1")
            with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env) as proc:
                try:
                    deadline = time.monotonic() + 10
                    while marker not in output:
                        if proc.poll() is not None or time.monotonic() > deadline:
                            raise ValueError(f"{label}: expected result missing")
                        if select.select([proc.stdout], [], [], .1)[0]:
                            output.extend(os.read(proc.stdout.fileno(), 4096))
                        if (len(output) > 65536 or b"FAILED" in output or b"YukinoXNU: exception" in output):
                            raise ValueError(f"{label}: unexpected exception or diagnostic failure")
                    if secure and b"NS protected groups RAZ/WI" not in output:
                        raise ValueError("NS security permissions were not exercised")
                    if level == 1 and b"permanent Group1 setup PASS delivered=3" not in output:
                        raise ValueError("permanent kernel timer setup was not exercised")
                    report["cases"].append({"label": label, "passed": True, "tested_cpu_count": 1,
                                            "security_enabled": secure})
                    print(f"{label}: PASS", flush=True)
                finally:
                    proc.terminate()
                    try:
                        tail, _ = proc.communicate(timeout=2)
                    except subprocess.TimeoutExpired:
                        proc.kill(); tail, _ = proc.communicate()
                    output.extend(tail)
                    (args.output / (label + ".log")).write_bytes(output)
        report["passed"] = True
    finally:
        (args.output / "validation.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
