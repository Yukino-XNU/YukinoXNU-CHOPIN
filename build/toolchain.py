#!/usr/bin/env python3
"""Fetch a checksummed Arm GNU toolchain into build/tools without system installs."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import fcntl
import hashlib
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import urllib.request

VERSION = "13.3.rel1"
BASE_URL = f"https://developer.arm.com/-/media/Files/downloads/gnu/{VERSION}/binrel/"
# Published by Arm alongside the release as <archive>.sha256asc.
HOSTS = {
    ("Darwin", "arm64"): (
        "darwin-arm64", "8aa5d4e4e8e073c652a964ff73bb82cf9db9844e60de6acbb596cfaba06db4b9"),
    ("Darwin", "x86_64"): (
        "darwin-x86_64", "4a373cdc735d7586225bbe2ad1c5004ec06e78c92624696efb817d83abc11714"),
    ("Linux", "x86_64"): (
        "x86_64", "7fedf894040580b1db747d06ac5d4263c46e591ffe7695656d1da5accb00a159"),
}
ROOT = Path(__file__).resolve().parent.parent


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def download(url, destination):
    # Range downloads avoid accepting a silently truncated large HTTP response.
    with urllib.request.urlopen(urllib.request.Request(url, method="HEAD"), timeout=30) as response:
        size = int(response.headers["Content-Length"])
        direct_url = response.geturl()
    if not 0 < size < 2 * 1024 * 1024 * 1024:
        raise RuntimeError("unexpected toolchain download size")
    step = 4 * 1024 * 1024
    with tempfile.TemporaryDirectory(prefix=".download-", dir=destination.parent) as directory:
        def chunk(start):
            end = min(start + step, size) - 1
            request = urllib.request.Request(direct_url, headers={"Range": f"bytes={start}-{end}"})
            for attempt in range(3):
                try:
                    with urllib.request.urlopen(request, timeout=30) as response:
                        if response.status != 206 or response.headers.get("Content-Range") != f"bytes {start}-{end}/{size}":
                            raise RuntimeError("server returned an unexpected byte range")
                        data = response.read(end - start + 2)
                    if len(data) != end - start + 1:
                        raise RuntimeError("truncated toolchain download")
                    path = Path(directory) / str(start)
                    path.write_bytes(data)
                    return path
                except (OSError, RuntimeError):
                    if attempt == 2:
                        raise
        with ThreadPoolExecutor(max_workers=8) as workers:
            paths = list(workers.map(chunk, range(0, size, step)))
        with destination.open("wb") as output:
            for path in paths:
                with path.open("rb") as source:
                    shutil.copyfileobj(source, output)


def ensure(prefix, host, checksum):
    tools = prefix.parent
    tools.mkdir(parents=True, exist_ok=True)
    with (tools / ".toolchain.lock").open("w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        binaries = [prefix / "bin" / f"aarch64-none-elf-{name}"
                    for name in ("gcc", "ld", "objcopy")]
        marker = prefix / ".yukinoxnu-sha256"
        if (marker.is_file() and marker.read_text().strip() == checksum and
                all(binary.is_file() for binary in binaries)):
            return
        cache = tools / "downloads"
        cache.mkdir(exist_ok=True)
        archive = cache / f"{prefix.name}.tar.xz"
        if not archive.is_file() or digest(archive) != checksum:
            partial = archive.with_suffix(archive.suffix + ".part")
            print(f"Downloading Arm GNU {VERSION} for {host}", flush=True)
            try:
                download(BASE_URL + archive.name, partial)
                if digest(partial) != checksum:
                    raise RuntimeError("toolchain SHA256 mismatch")
                partial.replace(archive)
            finally:
                partial.unlink(missing_ok=True)
        with tempfile.TemporaryDirectory(prefix=".extract-", dir=tools) as stage:
            subprocess.run(["tar", "-xJf", str(archive), "-C", stage], check=True)
            extracted = Path(stage) / prefix.name
            if not all((extracted / "bin" / binary.name).is_file() for binary in binaries):
                raise RuntimeError("toolchain archive is missing required executables")
            if prefix.exists():
                raise RuntimeError(f"incomplete toolchain exists at {prefix}; move it aside first")
            (extracted / marker.name).write_text(checksum + "\n")
            extracted.replace(prefix)
        subprocess.run([str(binaries[0]), "--version"], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", action="store_true", help="print path without downloading")
    args = parser.parse_args()
    try:
        host, checksum = HOSTS[(platform.system(), platform.machine())]
    except KeyError:
        parser.exit(1, "supported hosts: macOS arm64/x86_64 and Linux x86_64\n")
    prefix = ROOT / "build/tools" / f"arm-gnu-toolchain-{VERSION}-{host}-aarch64-none-elf"
    if args.prefix:
        print(prefix)
    else:
        ensure(prefix, host, checksum)


if __name__ == "__main__":
    main()
