#!/usr/bin/env python3
"""Build XNU's experimental source-only ARM64 profile entirely on Linux."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import sys
import time
import urllib.request

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / "build/tools/xnu-linux"
OUT = ROOT / "out/xnu/linux"
LLVM = ROOT / "build/tools/llvm/usr/lib/llvm-18/bin"
MANIFEST = ROOT / "build/xnu-linux.json"
DEVICE_CONFIG = None
sys.path.insert(0, str(ROOT / "build"))
from config import configuration, products
from functools import lru_cache


@lru_cache(maxsize=None)
def native_configuration(path):
    config = configuration(path)
    if config["XNU_NATIVE_SUPPORTED"] != "1":
        raise ValueError(f"native XNU is not enabled by {path}")
    return config


def selected_device():
    if DEVICE_CONFIG is not None:
        return Path(DEVICE_CONFIG).resolve()
    available = []
    for _, path in sorted(set(products().values())):
        config = configuration(ROOT / path)
        if config["XNU_NATIVE_SUPPORTED"] == "1":
            available.append(ROOT / path)
    if len(available) != 1:
        raise ValueError("select a native XNU device with --device-config")
    return available[0]


def patch_series(device_config=None):
    """Apply shared, SoC and device overlays in that order, without make evaluation."""
    config = Path(device_config or selected_device()).resolve()
    if not config.is_relative_to((ROOT / "devices").resolve()) or config.name != "device.mk":
        raise ValueError("XNU device configuration must be a devices/.../device.mk file")
    values = {}
    for line in config.read_text().splitlines():
        match = re.fullmatch(r"\s*(SOC_VENDOR|SOC)\s*:=\s*([A-Za-z0-9_-]+)\s*(?:#.*)?", line)
        if match:
            if match[1] in values:
                raise ValueError(f"duplicate {match[1]} in {config}")
            values[match[1]] = match[2]
    if set(values) != {"SOC_VENDOR", "SOC"}:
        raise ValueError(f"literal SOC_VENDOR and SOC are required in {config}")
    directories = (ROOT / "platform/common/xnu/8796",
                   ROOT / "platform" / values["SOC_VENDOR"] / values["SOC"] / "xnu/8796",
                   config.parent / "xnu/8796")
    result = []
    for directory in directories:
        for path in sorted(directory.glob("*.patch")):
            if not path.resolve().is_relative_to(ROOT.resolve()) or not path.is_file():
                raise ValueError(f"invalid XNU patch: {path}")
            result.append(path)
    return result


def bootstrap_sources():
    config = native_configuration(str(selected_device()))
    result = []
    for key in ("XNU_COMMON_SOURCES", "XNU_PLATFORM_SOURCES", "XNU_DEVICE_SOURCES"):
        for name in config[key].split():
            path = (ROOT / name).resolve()
            if not path.is_relative_to(ROOT) or not path.is_file():
                raise ValueError(f"invalid native source: {name}")
            if path in result:
                raise ValueError(f"duplicate native source: {name}")
            result.append(path)
    return result


def stage_target(path):
    config = native_configuration(str(selected_device()))
    mappings = dict(item.split("=", 1) for item in config["XNU_SOURCE_MAP"].split())
    name = str(path.relative_to(ROOT))
    if name in mappings:
        target = Path(mappings[name])
    else:
        filename = (path.parent.name + "_" + path.name if path.parent.name in ("block", "virtio", "ufs", "gpio", "i2c")
                    else "smccc.s" if path.suffix == ".S" else path.name)
        target = Path("libkern/yukino") / filename
    if target.is_absolute() or ".." in target.parts:
        raise ValueError(f"invalid native staging destination: {target}")
    return target


def digest(path):
    value = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for data in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(data)
    return value.hexdigest()


def pthread_patches():
    return sorted((ROOT / "platform/common/libpthread/514.100.2").glob("*.patch"))


def crypto_patches():
    return sorted((ROOT / "platform/common/bearssl/7bea48e5").glob("*.patch"))


def hfs_patches():
    return sorted((ROOT / "platform/common/hfs/627.100.6").glob("*.patch"))


def hid_patches():
    return sorted((ROOT / "platform/common/iohid/1915.140.3").glob("*.patch"))


def build_fingerprint():
    files = [Path(__file__), MANIFEST, ROOT / "xnu/source.json", selected_device(),
             ROOT / "build/xnu.mk", ROOT / "build/config.mk", ROOT / "build/config.py",
             ROOT / native_configuration(str(selected_device()))["PLATFORM_CONFIG"]]
    files += sorted(path for path in (ROOT / "build/linux").rglob("*")
                    if path.is_file() and "__pycache__" not in path.parts)
    files += patch_series()
    files += pthread_patches()
    files += crypto_patches()
    files += hfs_patches()
    files += hid_patches()
    files += bootstrap_sources()
    value = hashlib.sha256()
    for path in files:
        value.update(str(path.relative_to(ROOT)).encode() + b"\0")
        value.update(path.read_bytes())
    return value.hexdigest()


def environment():
    env = os.environ.copy()
    env.update(TMPDIR=str(TOOLS / "tmp"), LC_ALL="C")
    env["KERNEL_BUILD_DATE"] = os.environ.get("KERNEL_BUILD_DATE", "Sat Oct 24 00:00:00 UTC 2026")
    env["KERNEL_BUILD_OBJROOT"] = "YukinoXNU/xnu/linux"
    env["PATH"] = os.pathsep.join(map(str, [TOOLS / "bin", LLVM])) + os.pathsep + env["PATH"]
    return env


def run(args, log, cwd=ROOT):
    path = OUT / "logs" / (log + ".log")
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as stream:
        result = subprocess.run(list(map(str, args)), cwd=cwd, env=environment(),
                                stdout=stream, stderr=subprocess.STDOUT)
    if result.returncode:
        print("".join(path.read_text(errors="replace").splitlines(True)[-18:]), file=sys.stderr)
        raise RuntimeError(f"{log} failed ({result.returncode}); full log: {path}")
    print(f"{log}: OK", flush=True)


def fetch_file(url, checksum):
    cache = ROOT / "build/tools/downloads"
    cache.mkdir(parents=True, exist_ok=True)
    destination = cache / url.rsplit("/", 1)[-1]
    # apt-get encodes the epoch in cached filenames; accept only an exact hash.
    if not destination.exists():
        for candidate in cache.glob(destination.name.split("_", 1)[0] + "_*.deb"):
            if digest(candidate) == checksum:
                return candidate
    if destination.exists() and digest(destination) == checksum:
        return destination
    partial = destination.with_suffix(destination.suffix + ".part")
    try:
        req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0 YukinoXNU-build"})
        with urllib.request.urlopen(req, timeout=60) as source, partial.open("wb") as output:
            shutil.copyfileobj(source, output)
        if digest(partial) != checksum:
            raise ValueError(f"download SHA256 mismatch: {destination.name}")
        partial.replace(destination)
    finally:
        partial.unlink(missing_ok=True)
    return destination


def fetch_source(pin):
    destination = ROOT / "build/tools" / pin["directory"]

    def git(*args):
        return subprocess.check_output(["git", "-C", str(destination), *args], text=True).strip()

    if not destination.exists():
        destination.mkdir(parents=True)
        git("init", "--quiet")
        git("remote", "add", "origin", pin["repository"])
        git("fetch", "--quiet", "--depth=1", "origin", pin["commit"])
        git("-c", "advice.detachedHead=false", "checkout", "--quiet", "--detach", pin["commit"])
    if (git("rev-parse", "HEAD") != pin["commit"] or git("status", "--porcelain") or
            git("remote", "get-url", "origin") != pin["repository"]):
        raise ValueError(f"source differs from pin; refusing to reset {destination}")
    return destination


def bootstrap(manifest, jobs):
    if (platform.system(), platform.machine()) != ("Linux", "x86_64"):
        raise ValueError("this package recipe currently supports Linux x86_64 (Ubuntu 24.04 reference host)")
    for tool in ("git", "make", "gcc", "g++", "bison", "flex", "m4", "perl", "patch", "dpkg-deb"):
        if not shutil.which(tool):
            raise ValueError(f"missing Linux native build dependency: {tool}")
    for directory in (TOOLS / "bin", TOOLS / "tmp", TOOLS / "obj"):
        directory.mkdir(parents=True, exist_ok=True)
    packages = [{**package, "url": "https://archive.ubuntu.com/ubuntu/" + package["path"]}
                for package in manifest["packages"]]
    with ThreadPoolExecutor(max_workers=4) as workers:
        archives = list(workers.map(lambda package: fetch_file(package["url"], package["sha256"]), packages))
    for package, archive in zip(packages, archives):
        destination = TOOLS if package["package"] == "tcsh" else ROOT / "build/tools/llvm"
        run(["dpkg-deb", "-x", archive, destination], "extract-" + package["package"])
    sources = {name: fetch_source(pin) for name, pin in manifest["sources"].items()}
    obj = TOOLS / "obj/cctools"
    obj.mkdir(parents=True, exist_ok=True)
    if not (obj / "Makefile").exists():
        run([sources["cctools"] / "cctools/configure", "--prefix=" + str(TOOLS),
             "--target=arm64-apple-darwin22", "--disable-lto-support", "--disable-tapi-support"],
            "cctools-configure", obj)
    run(["make", f"-j{jobs}"], "cctools-build", obj)
    run(["make", "install"], "cctools-install", obj)
    mig = sources["mig"] / "migcom.tproj"
    obj = TOOLS / "obj/mig"
    obj.mkdir(parents=True, exist_ok=True)
    run(["bison", "-d", "-o", obj / "parser.c", mig / "parser.y"], "mig-parser")
    run(["flex", "-o", obj / "lexxer.c", mig / "lexxer.l"], "mig-lexer")
    files = [mig / (name + ".c") for name in "error global header mig routine server statement string type user utils".split()]
    run(["gcc", "-O2", '-DMIG_VERSION="bootstrap_cmds-138"', "-I" + str(mig),
         "-I" + str(obj), "-I" + str(sources["mig"] / "compat/non_apple"),
         *files, obj / "parser.c", obj / "lexxer.c", "-o", TOOLS / "bin/migcom"], "mig-build")
    shutil.copy2(mig / "mig.sh", TOOLS / "bin/mig")
    (TOOLS / "bin/mig").chmod(0o755)
    run(["g++", "-O2", "-std=c++17", "-I" + str(sources["iig"] / "include"),
         *[sources["iig"] / "src" / (name + ".cpp") for name in ("main", "parse", "codegen")],
         "-o", TOOLS / "bin/iig"], "iig-build")
    obj = TOOLS / "obj/unifdef"
    obj.mkdir(parents=True, exist_ok=True)
    (obj / "version.h").write_text('"@(#) $Version: unifdef-2.12 $\\n"\n')
    run(["gcc", "-O2", "-I" + str(obj), sources["unifdef"] / "unifdef.c", "-o", TOOLS / "bin/unifdef"], "unifdef-build")
    (TOOLS / "receipt.json").write_text(json.dumps({"manifest_sha256": digest(MANIFEST),
                                                  "kernel_support_archive": False}, indent=2) + "\n")


def prepare_source():
    run([sys.executable, ROOT / "build/fetch-xnu.py"], "xnu-source")
    patches = patch_series()
    fingerprint = hashlib.sha256((ROOT / "xnu/source.json").read_bytes() +
                                 json.dumps(native_configuration(str(selected_device())), sort_keys=True).encode() +
                                 b"".join(str(path.relative_to(ROOT)).encode() + b"\0" + path.read_bytes()
                                          for path in patches)).hexdigest()
    stamp = OUT / "source-patches.json"
    source = OUT / "source"
    if source.exists():
        if not stamp.exists() or json.loads(stamp.read_text())["sha256"] != fingerprint:
            history = OUT / "history" / ("source-" + str(time.time_ns()))
            history.mkdir(parents=True)
            source.rename(history / "source")
            if stamp.exists():
                stamp.rename(history / stamp.name)
            print(f"Preserved previous generated source: {history}", flush=True)
    if not source.exists():
        shutil.copytree(ROOT / "xnu/upstream", source, ignore=shutil.ignore_patterns(".git"))
        for patch in patches:
            run(["patch", "--batch", "--fuzz=0", "-p1", "-i", patch], patch.stem, source)
        stamp.write_text(json.dumps({"sha256": fingerprint}) + "\n")
    destination = source / "libkern/yukino"
    destination.mkdir(parents=True, exist_ok=True)
    targets = set()
    for path in bootstrap_sources():
        if path.suffix in (".c", ".S", ".cpp"):
            target = source / stage_target(path)
            if target in targets:
                raise ValueError(f"native sources collide at {target}")
            targets.add(target)
            target.parent.mkdir(parents=True, exist_ok=True)
            if not target.exists() or target.read_bytes() != path.read_bytes():
                shutil.copyfile(path, target)
                os.utime(target, None)
    # Historical patches contain registration entries for the first port.
    # Retain only the selected native modules; additional adapters register from
    # their configuration, without editing common patches or this builder.
    selected = {str(path.relative_to(source)) for path in targets}
    registered = set()
    for registry in ("libkern/conf/files", "iokit/conf/files.arm64"):
        path = source / registry
        lines = []
        for line in path.read_text().splitlines():
            words = line.split()
            if words and words[0].startswith("libkern/yukino/"):
                if words[0] not in selected:
                    continue
                registered.add(words[0])
            lines.append(line)
        text = "\n".join(lines) + "\n"
        if path.read_text() != text:
            path.write_text(text)
    with (source / "iokit/conf/files.arm64").open("a") as output:
        for name in sorted(selected - registered):
            if name.startswith("libkern/yukino/"):
                output.write(name + " optional iokitcpp\n")
    for executable in (ROOT / "build/linux").glob("*.py"):
        executable.chmod(0o755)
    return source


def stage_pthread(source, manifest):
    provider = ROOT / "build/tools" / manifest["sources"]["libpthread"]["directory"]
    target = source / "bsd/pthread/yukino_provider"
    for directory in ("kern", "private", "include"):
        shutil.copytree(provider / directory, target / directory, dirs_exist_ok=True)
    shutil.copy2(ROOT / "build/linux/sdk/TargetConditionals.h", target / "TargetConditionals.h")
    for patch in pthread_patches():
        run(["patch", "--batch", "--fuzz=0", "-p1", "-i", patch], "pthread-" + patch.stem, target)


def stage_crypto(source, manifest):
    provider = ROOT / "build/tools" / manifest["sources"]["bearssl"]["directory"]
    target = source / "libkern/crypto/yukino_bearssl"
    shutil.copytree(provider / "inc", target / "inc", dirs_exist_ok=True)
    (target / "src/symcipher").mkdir(parents=True, exist_ok=True)
    files = ("inner.h", "config.h", *["symcipher/" + name + ".c" for name in
             ("aes_ct", "aes_ct_enc", "aes_ct_dec", "aes_ct_cbcenc", "aes_ct_cbcdec")],
             "hash/md5.c", "hash/sha1.c", "hash/sha2big.c", "codec/dec32le.c", "codec/enc32le.c",
             "codec/dec32be.c", "codec/enc32be.c", "codec/dec64be.c", "codec/enc64be.c")
    for name in files:
        (target / "src" / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(provider / "src" / name, target / "src" / name)
    shutil.copy2(provider / "LICENSE.txt", target / "LICENSE.txt")
    for patch in crypto_patches():
        run(["patch", "--batch", "--fuzz=0", "-p1", "-i", patch], "bearssl-" + patch.stem, target)


def stage_hfs(source, manifest):
    provider = ROOT / "build/tools" / manifest["sources"]["hfs"]["directory"]
    target = source / "bsd/yukino_hfs"
    for directory in ("core", "hfs_encodings"):
        shutil.copytree(provider / directory, target / directory, dirs_exist_ok=True)
    shutil.copy2(ROOT / "build/linux/sdk/TargetConditionals.h", target / "TargetConditionals.h")
    for patch in hfs_patches():
        run(["patch", "--batch", "--fuzz=0", "-p1", "-i", patch], "hfs-" + patch.stem, target)


def stage_hid(source, manifest):
    pin=manifest["sources"]["iohid"]
    provider=ROOT/"build/tools"/pin["directory"]
    target=source/"iokit/Kernel/arm/yukino_hid"
    target.mkdir(parents=True,exist_ok=True)
    for name,relative in pin["files"].items():
        if Path(name).name!=name or ".." in Path(relative).parts:
            raise ValueError("invalid HID provider path")
        shutil.copy2(provider/relative,target/name)
    for patch in hid_patches():
        run(["patch","--batch","--fuzz=0","-p1","-i",patch],"iohid-"+patch.stem,target)
    for source_name,target_name in (("event_service.h","IOHIDEventService.h"),
                                    ("debug.h","IOHIDDebug.h"),("graphics_types.h","IOGraphicsTypes.h")):
        shutil.copy2(ROOT/"application/hid"/source_name,target/target_name)


def stage_sdk(manifest):
    sdk = OUT / "sdk"
    sources = {name: ROOT / "build/tools" / pin["directory"] for name, pin in manifest["sources"].items()}
    for relative, filename in (("usr/local/libexec", "availability.pl"), ("usr/include", "AvailabilityVersions.h")):
        directory = sdk / relative
        directory.mkdir(parents=True, exist_ok=True)
        shutil.copy2(sources["availability"] / filename, directory / filename)
    (sdk / "usr/local/libexec/availability.pl").chmod(0o755)
    for directory in ("include", "private"):
        shutil.copytree(sources["libplatform"] / directory, sdk / "usr/local/include", dirs_exist_ok=True)
    destination = sdk / "usr/local/include/kernel/os"
    destination.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "build/linux/sdk/TargetConditionals.h", destination.parent / "TargetConditionals.h")
    (sdk / "usr/local/lib/kernel/platform").mkdir(parents=True, exist_ok=True)
    for header in (sources["libdispatch"] / "os").glob("*.h"):
        result = subprocess.run([str(TOOLS / "bin/unifdef"), "-DKERNEL=1", "-DOS_FIREHOSE_SPI=1",
                                 "-DOS_VOUCHER_ACTIVITY_SPI_TYPES=1", "-UOS_VOUCHER_ACTIVITY_SPI", str(header)],
                                stdout=subprocess.PIPE, check=False)
        if result.returncode not in (0, 1):
            raise ValueError(f"unifdef failed on {header}")
        (destination / header.name).write_bytes(result.stdout)


def make_options(source, jobs):
    options = {"SRCROOT": source, "VERSDIR": source, "OBJROOT": OUT / "obj", "SYMROOT": OUT / "sym",
               "DSTROOT": OUT / "dst", "SDKROOT_RESOLVED": OUT / "sdk", "HOST_SDKROOT_RESOLVED": "/",
               "SDKVERSION": "13.5", "PLATFORM": "MacOSX", "PLATFORMPATH": OUT / "sdk", "HOST_OS_VERSION": "0",
               "PLUTIL": ROOT / "build/linux/plutil.py", "CC": ROOT / "build/linux/target-cc.py",
               "CXX": ROOT / "build/linux/target-cc.py", "HOST_CC": ROOT / "build/linux/host-cc.py",
               "HOST_FLEX": "flex", "HOST_BISON": "bison", "HOST_GM4": "m4",
               # These are Linux ELF build tools, with no Mach-O signing step.
               "HOST_CODESIGN": "/bin/true", "HOST_CODESIGN_ALLOCATE": "/bin/true",
               "MIG": TOOLS / "bin/mig", "MIGCOM": TOOLS / "bin/migcom", "MIGCC": ROOT / "build/linux/target-cc.py",
               "IIG": TOOLS / "bin/iig", "UNIFDEF": TOOLS / "bin/unifdef", "DSYMUTIL": LLVM / "dsymutil",
               "ARCH_STRING_FOR_CURRENT_MACHINE_CONFIG": "arm64", "YUKINO_NO_KDK": "1",
               "LD_KERNEL_LIBS": "", "BUILD_STATIC_LINK": "0",
               "LDFLAGS_KERNEL_ONLY_CONFIG_RELEASEARM64": "",
               "LDFLAGS_KERNEL_ONLY_SUBARCH_arm64": "-Wl,-kernel,-threaded_starts_section",
               "BUILD_LTO": "0", "BUILD_DSYM": "0", "DO_CTFMERGE": "0", "CTFCONVERT": "", "CTFMERGE": "",
               "CTFINSERT": "", "CTFDUMP": "", "GIT": "git", "SCAN_BUILD": "",
               "MEMORY_SIZE": os.sysconf("SC_PHYS_PAGES") * os.sysconf("SC_PAGE_SIZE"),
               "SYSCTL_HW_PHYSICALCPU": jobs, "SYSCTL_HW_LOGICALCPU": jobs, "MAKEJOBS": f"-j{jobs}",
               "TARGET_CONFIGS": "RELEASE ARM64 VMAPPLE", "VERBOSE": "YES", "RC_DARWIN_KERNEL_VERSION": "22.6.0"}
    # Upstream tracks command-line flags, including for assembly. Changing our
    # wrappers/profile must invalidate objects just like changing the compiler.
    options["OTHER_CFLAGS"] = ("-DYUKINO_BUILD_ABI_HASH=" + build_fingerprint()[:16] +
                              " -I" + str(ROOT / "application/include") +
                              "".join(" -I" + str(ROOT / item) for item in
                                      native_configuration(str(selected_device()))["PLATFORM_INCLUDES"].split()) +
                              " -I" + str(source / "iokit/Kernel/arm/yukino_hid"))
    warnings = "unused-parameter missing-field-initializers unknown-warning-option deprecated-declarations unused-but-set-variable enum-enum-conversion enum-conversion reserved-identifier single-bit-bitfield-constant-conversion null-pointer-subtraction invalid-offsetof gnu-folding-constant reorder-init-list void-pointer-to-enum-cast void-pointer-to-int-cast pointer-to-int-cast sign-compare c99-designator cast-function-type-strict"
    options["WARNFLAGS_STD"] = "-Wall -Wextra -Werror " + " ".join("-Wno-" + name for name in warnings.split())
    for name in ("strip", "lipo", "libtool", "otool", "nm", "nmedit"):
        options[name.upper()] = TOOLS / ("bin/arm64-apple-darwin22-" + name)
    return options


def make(source, jobs, target):
    options = make_options(source, jobs)
    run(["make", "-r", "--output-sync=target", "-C", source, f"-j{jobs}",
         *[key + "=" + str(value) for key, value in options.items()], target], "xnu-" + target)


def core_options(source, jobs, component=None):
    options = make_options(source, jobs)
    target = OUT / "obj/RELEASE_ARM64_VMAPPLE"
    options.update(CURRENT_KERNEL_CONFIG="RELEASE", CURRENT_ARCH_CONFIG="ARM64",
                   CURRENT_MACHINE_CONFIG="VMAPPLE", CURRENT_BUILD_CONFIG="RELEASE^ARM64^VMAPPLE",
                   SOURCE=str(source) + "/", TARGET=target, OBJPATH=target, RELATIVE_SOURCE_PATH=".")
    if component:
        options.update(SOURCE=str(source / component) + "/", TARGET=target / component,
                       RELATIVE_SOURCE_PATH="./" + component)
    return options


def build_firehose(source, jobs, manifest):
    target = OUT / "obj/RELEASE_ARM64_VMAPPLE"
    configuration = target / "osfmk/conf"
    configuration.mkdir(parents=True, exist_ok=True)
    options = core_options(source, jobs, "osfmk/conf")
    options["TARGET"] = target / "osfmk"
    run(["make", "-r", "-C", configuration, "-f", source / "osfmk/conf/Makefile",
         *[key + "=" + str(value) for key, value in options.items()],
         target / "osfmk/RELEASE/Makefile"], "firehose-kernel-config")
    dispatch = ROOT / "build/tools" / manifest["sources"]["libdispatch"]["directory"]
    library = OUT / "sdk/usr/local/lib/kernel/libfirehose_kernel.a"
    obj = OUT / "firehose_buffer.o"
    recipe = OUT / "firehose.mk"
    # Use the real generated kernel configuration and matching ARM64 flags.
    # The library sees exported kernel APIs, as in Apple's libfirehose target.
    recipe.write_text(
        f"include {target}/osfmk/RELEASE/Makefile\n"
        ".PHONY: yukino-firehose\n"
        "yukino-firehose:\n"
        "\t$(KCC) $(filter-out -DMACH_KERNEL_PRIVATE -DXNU_KERNEL_PRIVATE,$(CFLAGS)) $(INCFLAGS) "
        "-DDISPATCH_USE_DTRACE=0 -DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1 "
        "-DOS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=0 "
        f"-I{dispatch} -I{source}/libkern/firehose -I{source}/libkern "
        f"-c {dispatch}/src/firehose/firehose_buffer.c -o {obj}\n"
        f"\t{TOOLS}/bin/arm64-apple-darwin22-ar rcs {library} {obj}\n")
    options = core_options(source, jobs, "osfmk")
    run(["make", "-r", "-C", target / "osfmk/RELEASE", "-f", recipe,
         *[key + "=" + str(value) for key, value in options.items()],
         "yukino-firehose"], "firehose-build")


def build_kernel(source, jobs):
    target = OUT / "obj/RELEASE_ARM64_VMAPPLE"
    options = core_options(source, jobs)
    # Upstream build_all builds every kernel component and the final Mach-O.
    # config_all additionally packages the complete macOS KDK KPI/dSYM SDK;
    # that is a different product from this source-only core-kernel profile.
    run(["make", "-r", "--output-sync=target", "-C", target, "-f", source / "Makefile", f"-j{jobs}",
         *[key + "=" + str(value) for key, value in options.items()], "build_all"], "xnu-kernel")
    kernel = target / "kernel.release.vmapple"
    undefined = subprocess.check_output([str(TOOLS / "bin/arm64-apple-darwin22-nm"), "-u", str(kernel)], text=True)
    if undefined.strip():
        raise ValueError("linked XNU still has undefined symbols")
    return kernel


def finish(kernel, manifest, fingerprint):
    if build_fingerprint()!=fingerprint:
        raise ValueError('source changed during the build; rerun before publishing artifacts')
    checker = OUT / "check-xnu"
    run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-fsanitize=address,undefined",
         "-I" + str(ROOT / "application/include"), ROOT / "build/check-xnu.c",
         ROOT / "application/xnu/macho.c", ROOT / "application/memory/ranges.c",
         "-o", checker], "check-xnu-build")
    inspection = subprocess.run([str(checker), str(kernel)], env=environment(), capture_output=True, text=True)
    (OUT / "logs/loader-inspect.log").write_text(inspection.stdout + inspection.stderr)
    if inspection.returncode:
        raise ValueError("Linux XNU does not pass the production lk Mach-O inspector; see logs/loader-inspect.log")
    layout = json.loads(inspection.stdout)
    if selected_device().parent.name == "xiaomi-chopin":
        kdata = kernel.read_bytes()
        magic, _, _, _, ncmds, _, _, _ = struct.unpack_from("<8I", kdata, 0)
        if magic != 0xfeedfacf:
            raise ValueError(f"unexpected Mach-O magic {magic:#x}")
        off = 32
        highest_va = 0
        for _ in range(ncmds):
            cmd, cmdsize = struct.unpack_from("<2I", kdata, off)
            if cmd == 0x19:
                segname = kdata[off + 8:off + 24].split(b"\0", 1)[0].decode("ascii", errors="replace")
                vmaddr, vmsize = struct.unpack_from("<2Q", kdata, off + 24)
                if segname == "__DATA" and vmsize > 0x00400000:
                    raise ValueError(f"RED LINE VIOLATION: __DATA vmsize {vmsize:#x} > 0x400000")
                if vmsize > 0 and vmaddr + vmsize > highest_va:
                    highest_va = vmaddr + vmsize
            off += cmdsize
        if layout["memory_size"] >= 0x03000000:
            raise ValueError(f"RED LINE VIOLATION: check-xnu memory_size {layout['memory_size']:#x} >= 0x03000000")
        if highest_va >= 0xfffffe0009000000:
            raise ValueError(f"RED LINE VIOLATION: highest_va {highest_va:#018x} >= 0xfffffe0009000000")
    output = OUT / "kernel"
    shutil.copy2(kernel, output.with_suffix(".part"))
    output.with_suffix(".part").replace(output)
    run([sys.executable, ROOT / "build/pack-xnu.py", "--kernel", output, "--output", OUT / "payload.bin",
         "--report", OUT / "payload.json"], "pack-xnu")
    patches = patch_series()
    receipt = {"success": True, "profile": manifest["profile"], "loader_inspection": layout,
               "xnu_source": json.loads((ROOT / "xnu/source.json").read_text()),
               "manifest_sha256": digest(MANIFEST),
               "build_fingerprint": fingerprint,
               "bootstrap_sources": {str(path.relative_to(ROOT)): digest(path) for path in bootstrap_sources()},
               "device_config": str(selected_device().relative_to(ROOT)),
               "patches": {str(path.relative_to(ROOT)): digest(path) for path in patches},
               "provider_patches": {str(path.relative_to(ROOT)): digest(path)
                                    for path in pthread_patches() + crypto_patches() + hfs_patches() + hid_patches()},
               "compiler": subprocess.check_output([str(LLVM / "clang"), "--version"], text=True).splitlines()[0],
               "undefined_symbols": [], "hardware_boot_verified": False, "ios_boot_verified": False,
               "artifacts": {str(path.relative_to(OUT)): {"size": path.stat().st_size, "sha256": digest(path)}
                             for path in (output, OUT / "payload.bin")}}
    (OUT / "build.json").write_text(json.dumps(receipt, indent=2) + "\n")
    print(f"Linux source-only XNU: {output}")
    print("Mach-O inspection and payload packaging passed; hardware boot is not verified.")


def main():
    global DEVICE_CONFIG, OUT
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", choices=("tools", "headers", "kernel"))
    parser.add_argument("--jobs", type=int, default=min(os.cpu_count() or 1, 12))
    parser.add_argument("--device-config", type=Path, default=DEVICE_CONFIG,
                        help="device.mk selecting native sources and overlays; auto-selects only if exactly one native product exists")
    parser.add_argument("--out", type=Path, help="isolated build output directory under out/")
    args = parser.parse_args()
    DEVICE_CONFIG = (args.device_config or selected_device()).resolve()
    if args.stage != "tools":
        native_configuration(str(DEVICE_CONFIG))
    OUT = (args.out or ROOT / "out" / DEVICE_CONFIG.parent.name / "xnu/linux").resolve()
    if not OUT.is_relative_to(ROOT / "out") or OUT == ROOT / "out":
        parser.error("--out must be a product build directory under out/")
    patch_series()  # Reject unsupported configuration before downloading or building.
    if not 1 <= args.jobs <= 128:
        parser.error("--jobs must be between 1 and 128")
    if any(character.isspace() for character in str(ROOT)):
        parser.error("XNU's upstream makefiles require a workspace path without whitespace")
    OUT.mkdir(parents=True, exist_ok=True)
    TOOLS.mkdir(parents=True, exist_ok=True)
    with (TOOLS / ".lock").open("w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if args.stage == "kernel":
            (OUT / "build.json").write_text(json.dumps({"success": False, "stage": args.stage,
                                                       "hardware_boot_verified": False}) + "\n")
        manifest = json.loads(MANIFEST.read_text())
        bootstrap(manifest, args.jobs)
        if args.stage == "tools":
            return
        fingerprint = build_fingerprint()
        source = prepare_source()
        stage_pthread(source, manifest)
        stage_crypto(source, manifest)
        stage_hfs(source, manifest)
        stage_hid(source, manifest)
        stage_sdk(manifest)
        install = TOOLS / "bin/install"
        install.unlink(missing_ok=True)
        install.symlink_to(OUT / "obj/SETUP/installfile/installfile")
        make(source, args.jobs, "exporthdrs")
        if args.stage == "kernel":
            build_firehose(source, args.jobs, manifest)
            kernel = build_kernel(source, args.jobs)
            finish(kernel, manifest, fingerprint)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, RuntimeError, OSError) as error:
        sys.exit(str(error))
