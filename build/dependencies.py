#!/usr/bin/env python3
"""Check host dependencies and install missing Debian/Ubuntu packages.

Pinned cross compilers, XNU host tools, QEMU and filesystem tools are supplied
by the existing checksummed recipes under build/tools, not system toolchains.
"""
import argparse
import ctypes
import os
from pathlib import Path
import platform
import shutil
import subprocess

ROOT = Path(__file__).resolve().parent.parent
TOOLS = {
    "base": {"make": "make", "git": "git", "tar": "tar", "gzip": "gzip", "xz": "xz-utils",
             "cp": "coreutils", "sed": "sed", "awk": "gawk", "grep": "grep", "find": "findutils"},
    "native": {"gcc": "build-essential", "g++": "build-essential", "bison": "bison", "flex": "flex",
               "m4": "m4", "perl": "perl", "patch": "patch", "dpkg-deb": "dpkg-dev"},
    "test": {"cc": "build-essential", "c++": "build-essential", "mke2fs": "e2fsprogs", "debugfs": "e2fsprogs"},
    "ios": {"cc": "build-essential", "c++": "build-essential", "patch": "patch", "dpkg-deb": "dpkg-dev",
            "fusermount3": "fuse3", "curl": "curl"},
    "qemu": {"qemu-system-aarch64": "qemu-system-arm"},
}
NATIVE_LIBRARIES = {"libffi.so.8": "libffi8", "libedit.so.2": "libedit2", "libzstd.so.1": "libzstd1",
                    "libtinfo.so.6": "libtinfo6", "libxml2.so.2": "libxml2"}


def profiles(targets, toolchain="gnu", all_deps=False):
    selected = {"base"}
    if all_deps:
        return set(TOOLS)
    if toolchain == "llvm" or any(t.startswith("xnu-linux") for t in targets):
        selected.add("native")
    if "test" in targets:
        selected.update(("native", "test", "ios", "qemu"))
    if any("smoke" in t for t in targets):
        selected.update(("test", "qemu"))
    if "ios-tools" in targets:
        selected.add("ios")
    return selected


def library_available():
    cc = shutil.which("cc") or shutil.which("gcc")
    if not cc:
        return False
    directory = ROOT / "build/tools/dependencies"
    directory.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy();env["TMPDIR"] = str(directory)
    # Compile and link both the header and library, not just an executable name.
    command = [cc, "-x", "c", "-", "-o", str(directory / f"zlib-check-{os.getpid()}"), "-lz"]
    try:
        r = subprocess.run(command, input='#include <zlib.h>\nint main(void){return zlibVersion()==0;}\n',
                           text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
        return r.returncode == 0
    finally:
        Path(command[5]).unlink(missing_ok=True)


def missing(selected):
    result = {}
    for profile in sorted(selected):
        for tool, package in TOOLS[profile].items():
            if tool == "qemu-system-aarch64" and (ROOT / "build/tools/llvm/usr/bin" / tool).is_file():
                continue
            if not shutil.which(tool):
                result[tool] = package
    if selected & {"native", "test", "ios"} and not library_available():
        result["zlib headers/library"] = "zlib1g-dev"
    if "native" in selected and platform.system() == "Linux":
        for library, package in NATIVE_LIBRARIES.items():
            try:
                ctypes.CDLL(library)
            except OSError:
                result[library] = package
    # urllib performs verified HTTPS downloads; require the OS certificate store.
    if platform.system() == "Linux" and not Path("/etc/ssl/certs/ca-certificates.crt").is_file():
        result["HTTPS CA certificates"] = "ca-certificates"
    return result


def ensure(selected, install=True):
    absent = missing(selected)
    if not absent:
        print("Host dependencies: OK (" + ", ".join(sorted(selected)) + ")", flush=True)
        return
    packages = sorted(set(absent.values()))
    print("Missing dependencies: " + ", ".join(sorted(absent)), flush=True)
    if not install:
        raise ValueError("missing packages: " + " ".join(packages))
    if platform.system() != "Linux" or not shutil.which("apt-get"):
        raise ValueError("automatic host package installation currently requires Debian/Ubuntu apt-get; missing: " + " ".join(packages))
    prefix = []
    if os.geteuid() != 0:
        if not shutil.which("sudo") or subprocess.run(["sudo", "-n", "true"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode:
            raise ValueError("automatic installation needs root or existing passwordless sudo; packages: " + " ".join(packages))
        prefix = ["sudo", "-n"]
    env = os.environ.copy();env["DEBIAN_FRONTEND"] = "noninteractive"
    subprocess.run(prefix + ["apt-get", "update"], check=True, env=env)
    subprocess.run(prefix + ["apt-get", "install", "-y", "--no-install-recommends", *packages], check=True, env=env)
    remaining = missing(selected)
    if remaining:
        raise ValueError("dependencies still unavailable after installation: " + ", ".join(remaining))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--check", action="store_true", help="check without installing")
    p.add_argument("--all", action="store_true")
    p.add_argument("--toolchain", choices=("gnu", "llvm"), default="gnu")
    p.add_argument("targets", nargs="*", default=["all"])
    a = p.parse_args()
    try:
        ensure(profiles(a.targets, a.toolchain, a.all), not a.check)
    except (ValueError, OSError, subprocess.CalledProcessError) as e:
        raise SystemExit(str(e)) from e
