#!/usr/bin/env python3
"""Minimal arm64 Mach-O ad-hoc signer with XML (slot 5) + iOS 16 DER (slot 7) entitlements."""
import hashlib
import plistlib
import struct
import sys

MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64 = 0x19
LC_CODE_SIGNATURE = 0x1D

CSMAGIC_EMBEDDED_SIGNATURE = 0xFADE0CC0
CSMAGIC_CODEDIRECTORY = 0xFADE0C02
CSMAGIC_EMBEDDED_ENTITLEMENTS = 0xFADE7171
CSMAGIC_EMBEDDED_DER_ENTITLEMENTS = 0xFADE7172
CSSLOT_CODEDIRECTORY = 0
CSSLOT_ENTITLEMENTS = 5
CSSLOT_DER_ENTITLEMENTS = 7
CS_ADHOC = 0x00000002
CS_HASHTYPE_SHA256 = 2
CS_EXECSEG_MAIN_BINARY = 0x1

def align(v, a):
    return (v + a - 1) & ~(a - 1)

def der_len(n):
    if n < 0x80:
        return bytes([n])
    b = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([0x80 | len(b)]) + b

def der_tlv(tag, payload):
    return bytes([tag]) + der_len(len(payload)) + payload

def encode_der_val(val):
    if isinstance(val, bool):
        return der_tlv(0x01, b"\xff" if val else b"\x00")
    if isinstance(val, int):
        if val == 0:
            return der_tlv(0x02, b"\x00")
        b = val.to_bytes((val.bit_length() + 8) // 8, "big", signed=True)
        return der_tlv(0x02, b)
    if isinstance(val, str):
        return der_tlv(0x0C, val.encode("utf-8"))
    if isinstance(val, list):
        return der_tlv(0x30, b"".join(encode_der_val(x) for x in val))
    if isinstance(val, dict):
        items = b"".join(
            der_tlv(0x30, der_tlv(0x0C, k.encode("utf-8")) + encode_der_val(val[k]))
            for k in sorted(val.keys())
        )
        return der_tlv(0x30, items)
    raise TypeError(f"Unsupported plist value type: {type(val)}")

def encode_der_entitlements(ent_dict):
    # iOS 15/16 CE DER format: APPLICATION 16 [ version=1, CONTEXT 16 [ pairs... ] ]
    pairs = b"".join(
        der_tlv(0x30, der_tlv(0x0C, k.encode("utf-8")) + encode_der_val(ent_dict[k]))
        for k in sorted(ent_dict.keys())
    )
    inner = der_tlv(0x02, b"\x01") + der_tlv(0xB0, pairs)
    return der_tlv(0x70, inner)

def sign_macho(in_path, out_path, ident, ent_path):
    data = bytearray(open(in_path, "rb").read())
    ent_xml = open(ent_path, "rb").read()
    ent_dict = plistlib.loads(ent_xml)
    ent_der = encode_der_entitlements(ent_dict)

    magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved = struct.unpack_from("<IIIIIIII", data, 0)
    assert magic == MH_MAGIC_64, f"Not 64-bit Mach-O: {hex(magic)}"

    off = 32
    linkedit_off = None
    text_filesize = 0
    cs_cmd_off = None
    cs_dataoff = None

    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmd == LC_SEGMENT_64:
            segname = data[off+8:off+24].rstrip(b"\x00")
            if segname == b"__TEXT":
                text_filesize = struct.unpack_from("<Q", data, off + 48)[0]
            elif segname == b"__LINKEDIT":
                linkedit_off = off
        elif cmd == LC_CODE_SIGNATURE:
            cs_cmd_off = off
            cs_dataoff, _ = struct.unpack_from("<II", data, off + 8)
        off += cmdsize

    assert linkedit_off is not None, "__LINKEDIT not found"
    assert cs_cmd_off is not None, "LC_CODE_SIGNATURE not found"

    code_limit = cs_dataoff
    data = data[:code_limit]
    pad = align(code_limit, 16) - code_limit
    if pad:
        data.extend(b"\x00" * pad)
        code_limit = len(data)

    ent_blob = struct.pack(">II", CSMAGIC_EMBEDDED_ENTITLEMENTS, 8 + len(ent_xml)) + ent_xml
    der_blob = struct.pack(">II", CSMAGIC_EMBEDDED_DER_ENTITLEMENTS, 8 + len(ent_der)) + ent_der
    ent_hash = hashlib.sha256(ent_blob).digest()
    der_hash = hashlib.sha256(der_blob).digest()

    page_size = 4096
    page_shift = 12
    n_code_slots = (code_limit + page_size - 1) // page_size
    n_special_slots = 7
    ident_bytes = ident.encode("utf-8") + b"\x00"

    cd_hdr_size = 88
    ident_offset = cd_hdr_size
    hash_offset = ident_offset + len(ident_bytes) + n_special_slots * 32
    cd_len = hash_offset + n_code_slots * 32

    special = bytearray(n_special_slots * 32)
    # special slots are ordered -7, -6, -5, -4, -3, -2, -1
    special[0:32] = der_hash   # slot -7 (DER entitlements)
    special[64:96] = ent_hash  # slot -5 (XML entitlements)

    sb_hdr_len = 12 + 3 * 8
    cd_off_in_sb = sb_hdr_len
    ent_off_in_sb = cd_off_in_sb + cd_len
    der_off_in_sb = ent_off_in_sb + len(ent_blob)
    sb_len = der_off_in_sb + len(der_blob)
    total_file_size = code_limit + sb_len

    struct.pack_into("<II", data, cs_cmd_off + 8, code_limit, sb_len)

    vmaddr, vmsize, fileoff, filesize = struct.unpack_from("<QQQQ", data, linkedit_off + 24)
    new_filesize = total_file_size - fileoff
    new_vmsize = align(new_filesize, 0x4000)
    struct.pack_into("<Q", data, linkedit_off + 32, new_vmsize)
    struct.pack_into("<Q", data, linkedit_off + 48, new_filesize)

    code_hashes = bytearray()
    for i in range(n_code_slots):
        s = i * page_size
        e = min(s + page_size, code_limit)
        code_hashes.extend(hashlib.sha256(data[s:e]).digest())

    cd_hdr = struct.pack(
        ">9I4B4I4Q",
        CSMAGIC_CODEDIRECTORY,
        cd_len,
        0x00020400,
        CS_ADHOC,
        hash_offset,
        ident_offset,
        n_special_slots,
        n_code_slots,
        code_limit,
        32,
        CS_HASHTYPE_SHA256,
        0,
        page_shift,
        0, 0, 0, 0,
        0,
        0,
        text_filesize,
        CS_EXECSEG_MAIN_BINARY,
    )
    assert len(cd_hdr) == 88
    cd_blob = cd_hdr + ident_bytes + bytes(special) + bytes(code_hashes)
    assert len(cd_blob) == cd_len

    sb = (
        struct.pack(">III", CSMAGIC_EMBEDDED_SIGNATURE, sb_len, 3)
        + struct.pack(">II", CSSLOT_CODEDIRECTORY, cd_off_in_sb)
        + struct.pack(">II", CSSLOT_ENTITLEMENTS, ent_off_in_sb)
        + struct.pack(">II", CSSLOT_DER_ENTITLEMENTS, der_off_in_sb)
        + cd_blob
        + ent_blob
        + der_blob
    )
    assert len(sb) == sb_len

    data.extend(sb)
    open(out_path, "wb").write(data)
    print(f"SIGNED {out_path} ({len(data)} B, slots={n_code_slots}, xml={len(ent_xml)}B, der={len(ent_der)}B)")

if __name__ == "__main__":
    sign_macho(sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4])
