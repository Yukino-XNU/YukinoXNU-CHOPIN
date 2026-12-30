#!/usr/bin/env python3
"""Inject LC_LOAD_DYLIB into a 64-bit arm64 Mach-O and re-sign with ad-hoc CodeDirectory v0x20400,
preserving ALL original XML (slot 5) and DER (slot 7) entitlements, ident, teamid, and platform."""
import hashlib
import struct
import sys

MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64 = 0x19
LC_LOAD_DYLIB = 0xC
LC_CODE_SIGNATURE = 0x1D

CSMAGIC_EMBEDDED_SIGNATURE = 0xFADE0CC0
CSMAGIC_CODEDIRECTORY = 0xFADE0C02
CSMAGIC_EMBEDDED_ENTITLEMENTS = 0xFADE7171
CSMAGIC_EMBEDDED_DER_ENTITLEMENTS = 0xFADE7172
CS_ADHOC = 0x00000002
CS_HASHTYPE_SHA256 = 2
CS_EXECSEG_MAIN_BINARY = 0x1

def align(v, a):
    return (v + a - 1) & ~(a - 1)

def inject_and_resign(in_path, out_path, dylib_path):
    data = bytearray(open(in_path, "rb").read())
    magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved = struct.unpack_from("<8I", data, 0)
    assert magic == MH_MAGIC_64, f"Not thin 64-bit Mach-O: {hex(magic)}"

    off = 32
    linkedit_off = None
    text_filesize = 0
    first_sect_off = 1 << 30
    cs_cmd_off = None
    cs_dataoff = None
    cs_datasize = None

    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmd == LC_SEGMENT_64:
            segname = data[off+8:off+24].rstrip(b"\x00")
            if segname == b"__TEXT":
                text_filesize = struct.unpack_from("<Q", data, off + 48)[0]
                nsects = struct.unpack_from("<I", data, off + 64)[0]
                for s in range(nsects):
                    soff = struct.unpack_from("<I", data, off + 72 + s * 80 + 48)[0]
                    if soff > 0 and soff < first_sect_off:
                        first_sect_off = soff
            elif segname == b"__LINKEDIT":
                linkedit_off = off
        elif cmd == LC_CODE_SIGNATURE:
            cs_cmd_off = off
            cs_dataoff, cs_datasize = struct.unpack_from("<II", data, off + 8)
        off += cmdsize

    assert linkedit_off is not None and cs_cmd_off is not None, "Missing __LINKEDIT or LC_CODE_SIGNATURE"

    # Extract original XML/DER entitlements + ident + teamid + platform from existing signature
    sb_orig = bytes(data[cs_dataoff:cs_dataoff + cs_datasize])
    smag, slen, scnt = struct.unpack_from(">III", sb_orig, 0)
    assert smag == CSMAGIC_EMBEDDED_SIGNATURE, f"Bad SuperBlob magic {hex(smag)}"

    ent_xml_blob = None
    ent_der_blob = None
    ident_bytes = b"com.apple.springboard\x00"
    team_bytes = b""
    platform = 0

    for i in range(scnt):
        btype, boff = struct.unpack_from(">II", sb_orig, 12 + i * 8)
        bmag, blen = struct.unpack_from(">II", sb_orig, boff)
        blob = sb_orig[boff:boff + blen]
        if btype == 5 and bmag == CSMAGIC_EMBEDDED_ENTITLEMENTS:
            ent_xml_blob = blob
        elif btype == 7 and bmag == CSMAGIC_EMBEDDED_DER_ENTITLEMENTS:
            ent_der_blob = blob
        elif btype in (0, 0x1000) and bmag == CSMAGIC_CODEDIRECTORY and ident_bytes == b"com.apple.springboard\x00":
            id_off = struct.unpack_from(">I", blob, 20)[0]
            end_id = blob.index(b"\x00", id_off)
            ident_bytes = blob[id_off:end_id + 1]
            platform = blob[38]
            ver = struct.unpack_from(">I", blob, 8)[0]
            if ver >= 0x20200:
                tm_off = struct.unpack_from(">I", blob, 48)[0]
                if tm_off > 0 and tm_off < len(blob):
                    end_tm = blob.index(b"\x00", tm_off)
                    team_bytes = blob[tm_off:end_tm + 1]

    # Append LC_LOAD_DYLIB in header padding
    lc_end = 32 + sizeofcmds
    name_bytes = dylib_path.encode("utf-8") + b"\x00"
    lc_size = align(24 + len(name_bytes), 8)
    avail = first_sect_off - lc_end
    assert avail >= lc_size, f"Not enough header padding: avail={avail}, need={lc_size}"

    lc_bytes = struct.pack("<IIIIII", LC_LOAD_DYLIB, lc_size, 24, 2, 0x00010000, 0x00010000) + name_bytes
    lc_bytes += b"\x00" * (lc_size - len(lc_bytes))
    data[lc_end:lc_end + lc_size] = lc_bytes
    struct.pack_into("<II", data, 16, ncmds + 1, sizeofcmds + lc_size)

    # Rebuild ad-hoc CodeDirectory v0x20400
    code_limit = cs_dataoff
    data = data[:code_limit]
    pad = align(code_limit, 16) - code_limit
    if pad:
        data.extend(b"\x00" * pad)
        code_limit = len(data)

    n_special = 7 if ent_der_blob else (5 if ent_xml_blob else 0)
    n_code = (code_limit + 4095) // 4096
    cd_hdr_size = 88
    id_off = cd_hdr_size
    tm_off = (id_off + len(ident_bytes)) if team_bytes else 0
    hash_off = id_off + len(ident_bytes) + len(team_bytes) + n_special * 32
    cd_len = hash_off + n_code * 32

    blobs = [(0, None)]
    if ent_xml_blob:
        blobs.append((5, ent_xml_blob))
    if ent_der_blob:
        blobs.append((7, ent_der_blob))

    sb_hdr_len = 12 + len(blobs) * 8
    cur = sb_hdr_len + cd_len
    blob_offsets = [sb_hdr_len]
    for _, b in blobs[1:]:
        blob_offsets.append(cur)
        cur += len(b)
    sb_len = cur
    sb_aligned = align(sb_len, 16)
    total_file_size = code_limit + sb_aligned

    # Patch LC_CODE_SIGNATURE and __LINKEDIT before hashing pages
    struct.pack_into("<II", data, cs_cmd_off + 8, code_limit, sb_aligned)
    vmaddr, vmsize, fileoff, filesize = struct.unpack_from("<QQQQ", data, linkedit_off + 24)
    new_filesize = total_file_size - fileoff
    new_vmsize = align(new_filesize, 0x4000)
    struct.pack_into("<Q", data, linkedit_off + 32, new_vmsize)
    struct.pack_into("<Q", data, linkedit_off + 48, new_filesize)

    special = bytearray(n_special * 32)
    if ent_xml_blob and n_special >= 5:
        idx5 = (n_special - 5) * 32
        special[idx5:idx5 + 32] = hashlib.sha256(ent_xml_blob).digest()
    if ent_der_blob and n_special >= 7:
        idx7 = (n_special - 7) * 32
        special[idx7:idx7 + 32] = hashlib.sha256(ent_der_blob).digest()

    code_hashes = bytearray()
    for i in range(n_code):
        s = i * 4096
        e = min(s + 4096, code_limit)
        code_hashes.extend(hashlib.sha256(data[s:e]).digest())

    cd_hdr = struct.pack(
        ">9I4B4I4Q",
        CSMAGIC_CODEDIRECTORY,
        cd_len,
        0x00020400,
        CS_ADHOC,
        hash_off,
        id_off,
        n_special,
        n_code,
        code_limit,
        32,
        CS_HASHTYPE_SHA256,
        platform,
        12,
        0, 0, tm_off, 0,
        0,
        0,
        text_filesize,
        CS_EXECSEG_MAIN_BINARY,
    )
    cd_blob = cd_hdr + ident_bytes + team_bytes + bytes(special) + bytes(code_hashes)
    assert len(cd_blob) == cd_len

    sb = bytearray()
    sb.extend(struct.pack(">III", CSMAGIC_EMBEDDED_SIGNATURE, sb_len, len(blobs)))
    for (btype, _), boff in zip(blobs, blob_offsets):
        sb.extend(struct.pack(">II", btype, boff))
    sb.extend(cd_blob)
    for _, b in blobs[1:]:
        sb.extend(b)
    sb.extend(b"\x00" * (sb_aligned - len(sb)))

    data.extend(sb)
    open(out_path, "wb").write(data)
    print(f"INJECTED {dylib_path} -> {out_path} ({len(data)}B, pad_avail={avail}, xml={len(ent_xml_blob or b'')}, der={len(ent_der_blob or b'')}, plat={platform})")

if __name__ == "__main__":
    inject_and_resign(sys.argv[1], sys.argv[2], sys.argv[3])
