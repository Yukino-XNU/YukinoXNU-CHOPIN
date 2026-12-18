#!/usr/bin/env python3
"""Read device FDT, headers and optional full-slot backups; never write partitions.

DRAFT v2 (YX-M4b) of the corot-only official tool.

Compatibility contract:
  * With no new flags the command sequence, report fields and files are exactly
    the ones the official tool produces, so build/tests/test_capture.py keeps
    passing unmodified ("legacy mode").
  * Every generalisation is opt-in ("generic mode"): --expect, --allow-non-ab,
    --locate-partitions, --allow-missing-partitions. Generic mode additionally
    requires a new/empty output directory and refuses any unexpected device path.

Review fixes folded in (YX-M4b):
  1. Boot header layout is parsed per real v0..v4 structure: ramdisk_size is at
     offset 16 for v0-v2 (offset 12 is kernel_addr there) and at offset 12 for
     v3/v4. All other offsets are cross-checked against the declared sizes.
  2. Slot is decided exactly like the capture APK: ro.boot.slot_suffix, then
     ro.boot.slot, then ro.build.ab_update plus real boot/boot_a/boot_b
     existence. An undecidable slot stops partition collection.
  3. Device failures are classified (adb missing, transport, timeout, root,
     command failure) and never conflated with a confirmed-absent partition.
  4. Every output is create-only in generic mode, and generic mode requires an
     empty output directory.
  5. A header version outside 0..4 is reported as undetermined, never as v0.
  6. Extra report fields are only emitted in generic mode.
  7. Resolved partition paths are whitelist-validated before any command.
  8. Read-only is unchanged: no command can write to the device.

Not applied to the official tree.
"""
import argparse
import base64
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess

DEFAULT_EXPECT = ("corot:mt6985",)
# Candidate symlink farms, in the same preference order the capture APK uses.
PARTITION_DIRS = ("/dev/block/by-name", "/dev/block/bootdevice/by-name",
                  "/dev/block/platform/*/by-name", "/dev/block/platform/*/*/by-name")
# Explicit alternatives instead of a loose character class: every accepted shape
# is one the kernel/ueventd actually creates, and no component may contain '/'
# or '..'.
_PLATFORM_DIR = r"[A-Za-z0-9_.@-]+"
PARTITION_PATH = re.compile(
    r"/dev/block/(?:by-name|bootdevice/by-name"
    r"|platform/" + _PLATFORM_DIR + r"/by-name"
    r"|platform/" + _PLATFORM_DIR + r"/" + _PLATFORM_DIR + r"/by-name)/[a-z0-9_]+")
PARTITION_NAME = re.compile(r"[a-z0-9_]+")
# pstore console lives under one of these names depending on the kernel build.
PSTORE_NAMES = ("console-ramoops-0", "console-ramoops", "console-ramoops-1")
BOOT_MAGIC = b"ANDROID!"
VENDOR_BOOT_MAGIC = b"VNDRBOOT"
BOOT_HEADER_SIZE = {0: 1632, 1: 1648, 2: 1660, 3: 1580, 4: 1584}
VENDOR_BOOT_HEADER_SIZE = {3: 2112, 4: 2128}


class CaptureError(RuntimeError):
    """A classified capture failure; kind is machine-readable."""

    def __init__(self, kind, message):
        super().__init__(message)
        self.kind = kind


def _u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def _u64(data, offset):
    return struct.unpack_from("<Q", data, offset)[0]


def parse_boot_header(data):
    """Describe a boot/init_boot header without guessing an unknown layout."""
    if len(data) < 8:
        return {"format": "short", "bytes": len(data), "status": "truncated"}
    if data[:8] != BOOT_MAGIC:
        return {"format": "unknown", "head_hex": data[:16].hex(), "status": "unknown-magic"}
    if len(data) < 44:
        return {"format": "short", "bytes": len(data), "status": "truncated"}
    version = _u32(data, 40)
    if version in (3, 4):
        needed = BOOT_HEADER_SIZE[version]
        if len(data) < needed:
            return {"format": "boot", "version": version, "status": "truncated",
                    "bytes": len(data), "need": needed}
        info = {"format": "boot", "version": version,
                "kernel_size": _u32(data, 8), "ramdisk_size": _u32(data, 12),
                "os_version": _u32(data, 16), "header_size": _u32(data, 20),
                "page_size": 4096,
                "cmdline": data[44:44 + 1536].split(b"\0", 1)[0].decode("ascii", "replace")}
        if version == 4:
            info["signature_size"] = _u32(data, 1580)
        if info["header_size"] != needed:
            info["status"] = "inconsistent-header-size"
        elif any(data[24:40]):
            info["status"] = "non-zero-reserved"
        else:
            info["status"] = "parsed"
        return info
    if version in (0, 1, 2):
        needed = BOOT_HEADER_SIZE[version]
        if len(data) < needed:
            return {"format": "boot", "version": version, "status": "truncated",
                    "bytes": len(data), "need": needed}
        # v0-v2: kernel_addr@12, ramdisk_size@16, page_size@36, os_version@44.
        info = {"format": "boot", "version": version,
                "kernel_size": _u32(data, 8), "kernel_addr": _u32(data, 12),
                "ramdisk_size": _u32(data, 16), "ramdisk_addr": _u32(data, 20),
                "second_size": _u32(data, 24), "tags_addr": _u32(data, 32),
                "page_size": _u32(data, 36), "os_version": _u32(data, 44),
                "cmdline": data[64:576].split(b"\0", 1)[0].decode("ascii", "replace")}
        page = info["page_size"]
        if page < 512 or page > 65536 or page & (page - 1):
            info["status"] = "implausible-page-size"
        elif version == 1:
            info["recovery_dtbo_size"] = _u32(data, 1632)
            info["header_size"] = _u32(data, 1644)
            info["status"] = ("parsed" if info["header_size"] == needed
                              else "inconsistent-header-size")
        elif version == 2:
            info["recovery_dtbo_size"] = _u32(data, 1632)
            info["header_size"] = _u32(data, 1644)
            info["dtb_size"] = _u32(data, 1648)
            info["status"] = ("parsed" if info["header_size"] == needed
                              else "inconsistent-header-size")
        else:
            info["status"] = "parsed"
        return info
    return {"format": "unknown-version", "version_field": version,
            "head_hex": data[:64].hex(), "status": "undetermined-version",
            "reason": "header_version outside 0-4; no layout is assumed"}


def parse_vendor_boot(data):
    """Describe a vendor_boot header (v3/v4 layouts differ from boot headers)."""
    if len(data) < 8:
        return {"format": "short", "bytes": len(data), "status": "truncated"}
    if data[:8] != VENDOR_BOOT_MAGIC:
        return {"format": "unknown", "head_hex": data[:16].hex(), "status": "unknown-magic"}
    if len(data) < 12:
        return {"format": "short", "bytes": len(data), "status": "truncated"}
    version = _u32(data, 8)
    needed = VENDOR_BOOT_HEADER_SIZE.get(version)
    if needed is None:
        return {"format": "vendor_boot", "version": version,
                "status": "undetermined-version",
                "reason": "vendor_boot header_version outside 3-4"}
    if len(data) < needed:
        return {"format": "vendor_boot", "version": version, "status": "truncated",
                "bytes": len(data), "need": needed}
    info = {"format": "vendor_boot", "version": version,
            "page_size": _u32(data, 12), "kernel_addr": _u32(data, 16),
            "ramdisk_addr": _u32(data, 20), "vendor_ramdisk_size": _u32(data, 24),
            "tags_addr": _u32(data, 2076), "header_size": _u32(data, 2096),
            "dtb_size": _u32(data, 2100), "dtb_addr": _u64(data, 2104)}
    info["status"] = "parsed" if info["header_size"] == needed else "inconsistent-header-size"
    return info


def resolve_slot(suffix, slot_value, ab_update, boot_plain, boot_a, boot_b):
    """Port of CapturePlan.slot(): None means "do not read partitions"."""
    suffix, slot_value, ab_update = suffix.strip(), slot_value.strip(), ab_update.strip()
    if suffix in ("_a", "_b"):
        if slot_value and slot_value != suffix[1:]:
            return None
        return suffix
    if suffix:
        return None
    if slot_value in ("a", "b"):
        return "_" + slot_value
    if slot_value:
        return None
    if boot_plain and not boot_a and not boot_b and ab_update != "true":
        return ""
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial", default=os.environ.get("ANDROID_SERIAL"))
    parser.add_argument("--output", type=Path, default=Path("out/corot/inputs"))
    parser.add_argument("--adb", default="adb", help="adb executable (default: adb)")
    parser.add_argument("--bootloader", action="store_true",
                        help="also read and hash the active lk partition (at most 32 MiB)")
    parser.add_argument("--pstore", action="store_true",
                        help="also save the old ramoops console, when available (read only)")
    parser.add_argument("--images", nargs="+", choices=("boot", "vendor_boot", "init_boot", "dtbo", "vbmeta"),
                        default=[], help="also capture complete slot images (read only, at most 128 MiB each)")
    parser.add_argument("--slots", choices=("active", "a", "b", "both"), default="active",
                        help="slots for --images; headers and live FDT always describe the running slot")
    parser.add_argument("--expect", action="append", metavar="DEVICE:SOC",
                        help="accepted device/soc pairs; repeatable (default: corot:mt6985)")
    parser.add_argument("--allow-non-ab", action="store_true",
                        help="allow a slotless device once its slot is positively confirmed")
    parser.add_argument("--locate-partitions", action="store_true",
                        help="search every standard by-name farm and probe alternate pstore names")
    parser.add_argument("--allow-missing-partitions", action="store_true",
                        help="record absent partitions instead of aborting (implies --locate-partitions)")
    args = parser.parse_args()

    expected = args.expect or list(DEFAULT_EXPECT)
    generic = bool(args.allow_non_ab or args.locate_partitions or
                   args.allow_missing_partitions or args.expect)
    locate_enabled = bool(args.locate_partitions or args.allow_missing_partitions or generic)
    adb = [args.adb] + (["-s", args.serial] if args.serial else [])

    def run(*command):
        try:
            result = subprocess.run(adb + list(command), stdout=subprocess.PIPE,
                                    stderr=subprocess.PIPE, timeout=30)
        except FileNotFoundError:
            raise CaptureError("adb-unavailable",
                               f"adb executable not found: {args.adb}") from None
        except subprocess.TimeoutExpired:
            raise CaptureError("shell-timeout", "adb command timed out") from None
        except OSError as error:
            raise CaptureError("adb-unavailable", f"adb could not run: {error}") from None
        if result.returncode:
            stderr = result.stderr.decode("utf-8", "replace").strip()
            lowered = stderr.lower()
            if any(token in lowered for token in
                   ("no devices", "device not found", "device offline", "unauthorized",
                    "more than one device", "cannot connect", "protocol fault")):
                kind = "adb-transport"
            elif "timed out" in lowered:
                kind = "shell-timeout"
            else:
                kind = "command-failed"
            raise CaptureError(kind, "ADB read failed (" + kind + "): " + stderr[:200])
        return result.stdout

    def probe(shell_command):
        """Run a read-only shell probe as root; exit 2 means "positively absent".

        The snippet is grouped in a subshell before the pipe. Without the group
        the pipe binds only to the trailing `exit`, so a successful probe's
        printf would bypass base64 and the status would come from base64 alone.
        Verified on a real device shell (mksh R59) as well as in bash.
        """
        wrapped = shlex.quote(f"set -o pipefail; ( {shell_command} ) | base64")
        try:
            result = subprocess.run(adb + ["shell", "-T", "su", "-c", wrapped],
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
        except FileNotFoundError:
            raise CaptureError("adb-unavailable",
                               f"adb executable not found: {args.adb}") from None
        except subprocess.TimeoutExpired:
            raise CaptureError("shell-timeout", "adb probe timed out") from None
        except OSError as error:
            raise CaptureError("adb-unavailable", f"adb could not run: {error}") from None
        if result.returncode == 2:
            return None
        if result.returncode:
            stderr = result.stderr.decode("utf-8", "replace").strip()
            lowered = stderr.lower()
            kind = ("adb-transport" if any(token in lowered for token in
                    ("no devices", "device not found", "device offline", "unauthorized",
                     "cannot connect", "protocol fault")) else "command-failed")
            raise CaptureError(kind, "ADB probe failed (" + kind + "): " + stderr[:200])
        return base64.b64decode(b"".join(result.stdout.split()), validate=True)

    def prop(name):
        return run("shell", "getprop", name).decode().strip()

    def root_bytes(command):
        # Some rooted su transports apply CRLF conversion even with exec-out.
        # Encode on-device so the transferred binary remains byte-for-byte intact.
        encoded = run("shell", "-T", "su", "-c",
                      shlex.quote(f"set -o pipefail; {command} | base64"))
        return base64.b64decode(b"".join(encoded.split()), validate=True)

    def write_new(path, data):
        with path.open("xb") as file:
            file.write(data)
            file.flush()
            os.fsync(file.fileno())

    def dev_path(path):
        """Shell-quote a discovered device path.

        Legacy mode keeps the original unquoted literal commands verbatim (the
        official test mock matches on that exact shape); generic mode quotes
        because the path is discovered at runtime.
        """
        return shlex.quote(path) if generic else path

    located = {}

    def locate_ok(name):
        """Existence probe used only for slot resolution."""
        if not PARTITION_NAME.fullmatch(name):
            raise CaptureError("unsafe-path", f"invalid partition name {name!r}")
        probe_command = ("for d in " + " ".join(PARTITION_DIRS) +
                         f"; do if test -b \"$d/{name}\"; then printf '%s\\n' \"$d/{name}\"; exit 0; fi; done; exit 2")
        return probe(probe_command) is not None

    def locate(name):
        """Resolve one partition name.

        Legacy mode returns the single canonical path verbatim so emitted
        commands stay identical to the official tool. Generic mode searches
        every standard symlink farm and returns None only for a *confirmed*
        absent partition; transport/permission failures propagate.
        """
        if not PARTITION_NAME.fullmatch(name):
            raise CaptureError("unsafe-path", f"invalid partition name {name!r}")
        if not generic:
            return f"/dev/block/by-name/{name}"
        if name in located:
            return located[name]
        path = probe("for d in " + " ".join(PARTITION_DIRS) +
                     f"; do if test -b \"$d/{name}\"; then printf '%s\\n' \"$d/{name}\"; exit 0; fi; done; exit 2")
        if path is not None:
            path = path.decode("ascii", "replace").strip()
            if not PARTITION_PATH.fullmatch(path):
                raise CaptureError("unsafe-path", f"refusing unexpected partition path {path!r}")
            if path.rsplit("/", 1)[-1] != name:
                raise CaptureError(
                    "unsafe-path",
                    f"resolved path {path!r} does not end in the requested name {name!r}")
        located[name] = path
        return path

    device, soc, slot_suffix = (prop(name) for name in (
        "ro.product.device", "ro.board.platform", "ro.boot.slot_suffix"))
    pairs = [tuple(item.split(":", 1)) for item in expected if ":" in item]
    if not any(device == d and soc == s for d, s in pairs):
        parser.exit(1, f"device {device!r} / soc {soc!r} is not an accepted profile "
                       f"{sorted(expected)}; no files captured\n")
    if not generic:
        slot = slot_suffix
        if slot not in ("_a", "_b"):
            parser.exit(1, "expected corot / mt6985 with an A/B slot; no files captured\n")

    # Root must be established before any probe: a denied su must never look
    # like an absent partition.
    try:
        identity = run("shell", "su", "-c", "id")
    except CaptureError as error:
        if generic and error.kind in ("command-failed", "shell-timeout"):
            raise CaptureError("root-denied", "su is unavailable: " + str(error)) from None
        raise
    if b"uid=0(" not in identity:
        parser.exit(1, "ADB shell su did not grant root\n")

    if generic:
        # Decide the slot exactly like the capture APK before touching partitions.
        slot_prop = prop("ro.boot.slot")
        ab_update = prop("ro.build.ab_update")
        slot_evidence = {}
        if slot_suffix or slot_prop:
            slot = resolve_slot(slot_suffix, slot_prop, ab_update, False, False, False)
        else:
            boot_plain = locate_ok("boot")
            boot_a = locate_ok("boot_a")
            boot_b = locate_ok("boot_b")
            slot = resolve_slot(slot_suffix, slot_prop, ab_update, boot_plain, boot_a, boot_b)
            slot_evidence = {"boot": boot_plain, "boot_a": boot_a, "boot_b": boot_b}
        if slot is None:
            parser.exit(1, "cannot determine the active slot from ro.boot.slot_suffix, "
                           "ro.boot.slot, ro.build.ab_update and boot partition existence; "
                           "refusing to read partitions; no files captured\n")
        if not slot and not args.allow_non_ab:
            parser.exit(1, "slotless device (no A/B partitions); pass --allow-non-ab to confirm; "
                           "no files captured\n")
    if not slot and args.slots != "active":
        parser.exit(1, "slotless device: --slots a/b/both are unavailable\n")

    if generic:
        if args.output.exists() and any(args.output.iterdir()):
            parser.exit(1, "generic capture requires a new or empty output directory; "
                           "nothing was written\n")
    elif (args.images or args.pstore) and (args.output / "device.json").exists():
        parser.exit(1, "choose a fresh output directory; existing backup metadata must not be overwritten\n")
    args.output.mkdir(parents=True, exist_ok=True)
    fdt = root_bytes("cat /sys/firmware/fdt")
    if (len(fdt) < 40 or fdt[:4] != b"\xd0\x0d\xfe\xed" or
            _u32_be(fdt, 4) != len(fdt)):
        parser.exit(1, "invalid live FDT; not saved\n")
    if (args.output / "live.dtb").exists():
        parser.exit(1, "refusing to overwrite an existing live.dtb\n")
    write_new(args.output / "live.dtb", fdt)
    report = {"device": device, "soc": soc, "slot": slot,
              "fdt": {"size": len(fdt), "sha256": hashlib.sha256(fdt).hexdigest()},
              "headers": {}}
    report["verified_boot"] = {name: prop(name) for name in (
        "ro.boot.flash.locked", "ro.boot.verifiedbootstate", "ro.boot.vbmeta.device_state")}

    for name in ("boot", "vendor_boot", "init_boot", "dtbo"):
        part = f"{name}{slot}"
        path = locate(part)
        if path is None:
            if not args.allow_missing_partitions:
                raise CaptureError("partition-absent", f"{part} partition not found")
            report["headers"][name] = {"status": "absent"}
            continue
        data = root_bytes(f"dd if={dev_path(path)} bs=4096 count=1 2>/dev/null")
        if len(data) != 4096:
            raise RuntimeError(f"short {name} partition header")
        if (args.output / f"{name}{slot}.header").exists():
            parser.exit(1, f"refusing to overwrite existing {name}{slot}.header\n")
        write_new(args.output / f"{name}{slot}.header", data)
        info = {"sha256": hashlib.sha256(data).hexdigest()}
        if generic:
            parsed = parse_vendor_boot(data) if name == "vendor_boot" else parse_boot_header(data)
            info.update(parsed)
        elif name in ("boot", "init_boot") and data[:8] == BOOT_MAGIC:
            info.update(version=_u32(data, 40), kernel_size=_u32(data, 8),
                        ramdisk_size=_u32(data, 12))
        elif name == "vendor_boot" and data[:8] == VENDOR_BOOT_MAGIC:
            info.update(version=_u32(data, 8), page_size=_u32(data, 12),
                        dtb_size=_u32(data, 2100))
        report["headers"][name] = info
    if args.pstore:
        path = args.output / "console-ramoops-0"
        if path.exists():
            raise RuntimeError("refusing to overwrite a previously captured pstore console")
        pstore_source = "/sys/fs/pstore/console-ramoops-0"
        if locate_enabled:
            pstore_source = None
            for candidate in PSTORE_NAMES:
                found = probe(f"test -e /sys/fs/pstore/{candidate} || exit 2; "
                              f"printf '%s\\n' /sys/fs/pstore/{candidate}")
                if found:
                    pstore_source = f"/sys/fs/pstore/{candidate}"
                    break
        try:
            if pstore_source is None:
                raise CaptureError("partition-absent", "no pstore console")
            data = root_bytes(f"dd if={pstore_source} bs=4096 count=257 2>/dev/null")
        except CaptureError as error:
            # Legacy behaviour: any failed pstore read is "unavailable".
            # Generic mode keeps transport/permission failures fatal so they are
            # never silently reported as a missing console.
            if generic and error.kind != "partition-absent":
                raise
            report["pstore"] = {"status": "unavailable"}
        else:
            if len(data) > 1024 * 1024:
                raise RuntimeError("unexpected pstore console size; not saved")
            write_new(path, data)
            report["pstore"] = {"status": "captured", "size": len(data),
                                "sha256": hashlib.sha256(data).hexdigest(),
                                "lk_diagnostic_marker": any(marker in data for marker in (
                                    b"YukinoXNU: corot ramoops diagnostic v1 attached\n",
                                    b"lk: corot ramoops diagnostic v1 attached\n"))}
            if generic:
                report["pstore"]["source"] = pstore_source
                report["pstore"]["yukinoxnu_banner"] = b"YukinoXNU" in data
            report["pstore"]["non_ascii_or_control_bytes"] = sum(
                byte not in (9, 10, 13) and not 32 <= byte <= 126 for byte in data)
            report["pstore"]["debug_snapshot"] = {"status": "not_detected"}
            if b"YXS1 " in data:
                spec = importlib.util.spec_from_file_location("pstore_log", Path(__file__).with_name("pstore_log.py"))
                decoder = importlib.util.module_from_spec(spec)
                spec.loader.exec_module(decoder)
                try:
                    verified = decoder.decode(data)
                except ValueError:
                    report["pstore"]["debug_snapshot"] = {"status": "unverified"}
                else:
                    text = verified.pop("text").encode("ascii")
                    verified_path = args.output / "console-ramoops-0.verified.txt"
                    write_new(verified_path, text)
                    report["pstore"]["debug_snapshot"] = dict(verified, status="verified",
                        file=verified_path.name, sha256=hashlib.sha256(text).hexdigest())
                    report["pstore"]["lk_diagnostic_marker"] |= (
                        b"YukinoXNU: corot ramoops diagnostic v1 attached\n" in text)
            # A missing marker does not prove non-entry; RAM may not survive reset.
    report["images"] = {}
    if args.slots == "both":
        slots = ("_a", "_b")
    elif args.slots == "active":
        slots = (slot,)
    else:
        slots = ("_" + args.slots,)
    report["captured_slots"] = list(slots)
    for name, image_slot in ((name, image_slot) for image_slot in slots for name in dict.fromkeys(args.images)):
        part = f"{name}{image_slot}"
        path = locate(part)
        if path is None:
            if not args.allow_missing_partitions:
                raise CaptureError("partition-absent", f"{part} partition not found")
            report["images"][part] = {"status": "absent"}
            continue
        size = int(root_bytes(f"blockdev --getsize64 {dev_path(path)}").strip())
        if not 0 < size <= 128 * 1024 * 1024:
            raise RuntimeError("unexpected partition size; full image not read")
        expected_hash = root_bytes(f"sha256sum {dev_path(path)}").split()[0].decode("ascii")
        out_path = args.output / f"{part}.img"
        if out_path.exists():
            raise RuntimeError(f"refusing to overwrite existing backup: {out_path}")
        temporary = out_path.with_suffix(".img.partial")
        digest = hashlib.sha256()
        created = False
        try:
            with temporary.open("xb") as file:
                created = True
                for offset in range(0, size, 4 * 1024 * 1024):
                    count = min(4, (size - offset + 1048575) // 1048576)
                    data = root_bytes(f"dd if={dev_path(path)} bs=1048576 skip={offset // 1048576} count={count} 2>/dev/null")
                    if len(data) != min(4 * 1024 * 1024, size - offset):
                        raise RuntimeError("short partition transfer; image not saved")
                    file.write(data)
                    digest.update(data)
                file.flush()
                os.fsync(file.fileno())
            if digest.hexdigest() != expected_hash:
                raise RuntimeError("partition SHA256 mismatch; image not saved")
            after_hash = root_bytes(f"sha256sum {dev_path(path)}").split()[0].decode("ascii")
            if expected_hash != after_hash:
                raise RuntimeError("partition changed during capture; image not saved")
            os.link(temporary, out_path)  # Atomic publication without replacing another backup.
        finally:
            if created:
                temporary.unlink(missing_ok=True)
        key = name if args.slots == "active" else part
        report["images"][key] = {"partition": part, "size": size, "sha256": digest.hexdigest()}
        # Keep a usable manifest even if a later partition transfer fails.
        (args.output / "device.json").write_text(json.dumps(report, indent=2) + "\n")
    if args.bootloader:
        part = f"lk{slot}"
        path = locate(part)
        if path is None:
            if args.allow_missing_partitions:
                report["bootloader"] = {"status": "absent"}
            else:
                raise CaptureError("partition-absent", f"{part} partition not found")
        else:
            size = int(root_bytes(f"blockdev --getsize64 {dev_path(path)}").strip())
            if not 0 < size <= 32 * 1024 * 1024:
                raise RuntimeError("unexpected lk partition size; not read")
            image = root_bytes(f"cat {dev_path(path)}")
            expected_hash = root_bytes(f"sha256sum {dev_path(path)}").split()[0].decode("ascii")
            actual_hash = hashlib.sha256(image).hexdigest()
            if len(image) != size or actual_hash != expected_hash:
                raise RuntimeError("lk partition transfer size or SHA256 mismatch; not saved")
            lk_path = args.output / f"lk{slot}.img"
            if lk_path.exists():
                parser.exit(1, f"refusing to overwrite an existing {lk_path.name}\n")
            write_new(lk_path, image)
            report["bootloader"] = {"partition": part, "size": size, "sha256": actual_hash}
    if generic:
        report["capture_mode"] = "generic"
        report["slot_evidence"] = slot_evidence
    (args.output / "device.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


def _u32_be(data, offset):
    return struct.unpack_from(">I", data, offset)[0]


if __name__ == "__main__":
    main()
