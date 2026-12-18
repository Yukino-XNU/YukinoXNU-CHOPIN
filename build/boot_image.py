"""Bounded boot-image metadata helpers; no device access or signature bypass."""
import hashlib
import struct
import zlib


def align(value, page):
    return (value + page - 1) // page * page


def region(data, offset, size):
    if offset < 0 or size < 0 or offset > len(data) or size > len(data) - offset:
        raise ValueError("image component extends beyond its input")
    return data[offset:offset + size]


def fdt_info(data):
    if len(data) < 40:
        raise ValueError("truncated FDT header")
    magic, total, structure, strings, reserve, version, compatible, _, names_size, tree_size = struct.unpack_from(
        ">10I", data)
    if (magic != 0xD00DFEED or not 40 <= total <= 2 * 1024 * 1024 or total > len(data) or
            version < 17 or compatible > 17 or compatible > version or reserve < 40 or reserve % 8 or
            structure < 40 or structure % 4 or tree_size % 4 or strings < 40):
        raise ValueError("invalid or unsupported FDT header")
    tree = region(data[:total], structure, tree_size)
    names = region(data[:total], strings, names_size)
    end = reserve
    while True:
        address, size = struct.unpack(">QQ", region(data[:total], end, 16))
        end += 16
        if size > (1 << 64) - 1 - address: raise ValueError("FDT reservation overflows")
        if not address and not size: break
    ranges = ((structure, structure + tree_size), (strings, strings + names_size), (reserve, end))
    for i, a in enumerate(ranges):
        for b in ranges[i + 1:]:
            if a[0] < b[1] and b[0] < a[1] and a[0] != a[1] and b[0] != b[1]:
                raise ValueError("overlapping FDT blocks")
    at, depth, root, finished = 0, 0, False, False
    properties = [False] * 64
    root_compatible = []
    while at < len(tree):
        token, = struct.unpack(">I", region(tree, at, 4)); at += 4
        if token == 1:
            end = tree.find(b"\0", at)
            if end < 0 or depth >= 64 or (not depth and (root or end != at)):
                raise ValueError("invalid FDT node")
            if depth: properties[depth - 1] = False
            else: root = True
            properties[depth] = True
            depth += 1
            at = align(end + 1, 4)
        elif token == 2:
            if not depth: raise ValueError("unbalanced FDT")
            depth -= 1
        elif token == 3:
            if not depth or not properties[depth - 1]: raise ValueError("invalid FDT property order")
            size, name = struct.unpack(">II", region(tree, at, 8)); at += 8
            value = region(tree, at, size)
            if name >= len(names) or names.find(b"\0", name) < 0: raise ValueError("invalid FDT string")
            if depth == 1 and names[name:names.find(b"\0", name)] == b"compatible":
                if root_compatible or not value.endswith(b"\0"): raise ValueError("invalid root compatible")
                try: root_compatible = [part.decode("ascii") for part in value[:-1].split(b"\0")]
                except UnicodeDecodeError as error: raise ValueError("non-ASCII root compatible") from error
                if any(not part for part in root_compatible): raise ValueError("empty root compatible")
            at = align(at + size, 4)
        elif token == 4:
            continue
        elif token == 9:
            if depth or not root or at != len(tree): raise ValueError("invalid FDT end")
            finished = True
            break
        else:
            raise ValueError("invalid FDT token")
    if not finished: raise ValueError("unterminated FDT")
    return {"size": total, "sha256": hashlib.sha256(data[:total]).hexdigest(),
            "compatible": root_compatible}


def dt_image_info(data):
    if data[:4] == b"\xd0\x0d\xfe\xed":
        info = fdt_info(data)
        if info["size"] != len(data): raise ValueError("unexpected data after raw DTB")
        return {"kind": "fdt", "entries": [{"offset": 0, **info}]}
    if len(data) < 32: raise ValueError("missing DT image")
    magic, total, header, entry_size, count, entries, page, version = struct.unpack_from(">8I", data)
    if (magic != 0xD7B7AB1E or total != len(data) or header != 32 or entry_size != 32 or
            not 1 <= count <= 128 or entries < header or version != 0 or
            page < 512 or page > 65536 or page & (page - 1)):
        raise ValueError("invalid or unsupported Android DT table")
    region(data, entries, count * entry_size)
    table_end = entries + count * entry_size
    result, occupied = [], []
    for index in range(count):
        size, offset, identity, revision, *custom = struct.unpack_from(">8I", data, entries + index * entry_size)
        if offset < table_end: raise ValueError("DTB overlaps DT table")
        payload = region(data, offset, size)
        for start, end in occupied:
            if offset < end and start < offset + size: raise ValueError("overlapping DT entries")
        occupied.append((offset, offset + size))
        info = fdt_info(payload)
        if info["size"] != size: raise ValueError("DT entry size differs from FDT size")
        result.append({"offset": offset, "id": identity, "revision": revision, "custom": custom, **info})
    return {"kind": "android-dt-table", "version": version, "page_size": page, "entries": result}


def vendor_info(data):
    if len(data) < 2112 or data[:8] != b"VNDRBOOT": raise ValueError("vendor_boot image required")
    version, page, kernel, ramdisk, ramdisk_size = struct.unpack_from("<5I", data, 8)
    header, dtb_size, dtb_address = struct.unpack_from("<IIQ", data, 2096)
    if (version not in (3, 4) or header != (2128 if version == 4 else 2112) or
            page < header or page > 65536 or page & (page - 1) or not dtb_size):
        raise ValueError("invalid vendor_boot layout")
    region(data, 0, header)
    dtb_offset = align(header, page) + align(ramdisk_size, page)
    dtb = region(data, dtb_offset, dtb_size)
    return {"version": version, "page_size": page, "kernel_address": kernel,
            "ramdisk_address": ramdisk, "tags_address": struct.unpack_from("<I", data, 2076)[0],
            "dtb_address": dtb_address, "dtb_offset": dtb_offset, "dtb_size": dtb_size,
            "dtb": dt_image_info(dtb)}


def gzip_payload(data):
    """Deterministic gzip with no optional header fields (MTK's simple decoder)."""
    compressor = zlib.compressobj(9, zlib.DEFLATED, -15)
    compressed = compressor.compress(data) + compressor.flush()
    return b"\x1f\x8b\x08\0\0\0\0\0\x02\xff" + compressed + struct.pack("<II", zlib.crc32(data), len(data))


def empty_ramdisk():
    # Deterministic newc trailer in gzip; non-empty payload for diagnostic boots.
    name = b"TRAILER!!!\0"
    fields = [0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, len(name), 0]
    cpio = b"070701" + b"".join(f"{value:08x}".encode() for value in fields) + name
    return gzip_payload(cpio + bytes((-len(cpio)) % 4))


def pack_v2(header, kernel, vendor, live_fdt=None, ramdisk=None, compression="gzip", partition_size=None):
    if (len(header) < 1584 or header[:8] != b"ANDROID!" or
            struct.unpack_from("<I", header, 40)[0] != 4 or
            struct.unpack_from("<I", header, 20)[0] != 1584 or
            not struct.unpack_from("<I", header, 8)[0] or struct.unpack_from("<I", header, 12)[0]):
        raise ValueError("expected the captured kernel-only boot v4 header, not init_boot")
    if (len(kernel) < 68 or len(kernel) >= 1 << 32 or kernel[56:60] != b"ARM\x64" or
            struct.unpack_from("<Q", kernel, 16)[0] != len(kernel) or
            struct.unpack_from("<I", kernel)[0] & 0xFC000000 != 0x14000000):
        raise ValueError("invalid raw lk Image")
    branch, reserved, offset, size, flags, r2, r3, r4, _, pe = struct.unpack_from("<IIQQQQQQII", kernel)
    displacement = branch & 0x3ffffff
    if displacement & (1 << 25): displacement -= 1 << 26
    if (not 64 <= displacement * 4 < len(kernel) or offset != 0x80000 or flags != 8 or
            any((reserved, r2, r3, r4, pe))):
        raise ValueError("unsupported lk entry header")
    source = vendor_info(vendor)
    if live_fdt is not None:
        live = set(fdt_info(live_fdt)["compatible"])
        if not live or not any(live.intersection(entry["compatible"]) for entry in source["dtb"]["entries"]):
            raise ValueError("vendor DTB does not match live FDT compatible")
    dtb = region(vendor, source["dtb_offset"], source["dtb_size"])
    ramdisk = empty_ramdisk() if ramdisk is None else ramdisk
    if not ramdisk or len(ramdisk) >= 1 << 32: raise ValueError("non-empty bounded ramdisk required")
    kernel_address, ramdisk_address, dtb_address = (source[key] for key in (
        "kernel_address", "ramdisk_address", "dtb_address"))
    if kernel_address % source["page_size"]: raise ValueError("kernel load address must be page aligned")
    loaded = ((kernel_address, len(kernel)), (ramdisk_address, len(ramdisk)), (dtb_address, len(dtb)))
    for index, (base, size) in enumerate(loaded):
        if not base or size > (1 << 64) - 1 - base: raise ValueError("invalid load range")
        for other, length in loaded[index + 1:]:
            if base < other + length and other < base + size: raise ValueError("overlapping load ranges")
    if compression == "gzip": kernel = gzip_payload(kernel)
    elif compression != "none": raise ValueError("unsupported kernel compression")
    command = header[44:1580].split(b"\0", 1)[0] + b" " + vendor[28:2076].split(b"\0", 1)[0]
    command = command.strip()
    if len(command) >= 1536: raise ValueError("combined stock command line exceeds v2 capacity")
    result = bytearray(1660)
    result[:8] = b"ANDROID!"
    struct.pack_into("<10I", result, 8, len(kernel), kernel_address, len(ramdisk), ramdisk_address,
                     0, 0, source["tags_address"], source["page_size"], 2,
                     struct.unpack_from("<I", header, 16)[0])
    result[48:64] = vendor[2080:2096]
    result[64:576] = command[:512].ljust(512, b"\0")
    result[608:1632] = command[512:].ljust(1024, b"\0")
    digest = hashlib.sha1()
    for payload in (kernel, ramdisk, b"", b"", dtb):
        digest.update(payload); digest.update(struct.pack("<I", len(payload)))
    result[576:608] = digest.digest().ljust(32, b"\0")
    struct.pack_into("<I", result, 1644, 1660)
    struct.pack_into("<IQ", result, 1648, len(dtb), dtb_address)
    page = source["page_size"]
    for payload in (kernel, ramdisk, dtb):
        result.extend(bytes((-len(result)) % page)); result.extend(payload)
    result.extend(bytes((-len(result)) % page))
    if partition_size is not None and (partition_size <= 0 or len(result) > partition_size):
        raise ValueError("boot image exceeds the device boot partition size")
    return bytes(result), source
