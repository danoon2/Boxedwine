#!/usr/bin/env python3
"""Patch only the Force Commander automation fixture's original SMUSH DLL.

Public download and web-demo publishing must not use this module. The pure
build_patch function is intended for the LAN automation archive packager.
"""
from pathlib import Path
import argparse
import hashlib
import json
import struct

ORIGINAL_SHA256 = "7487b5bf6fa4eb5f35854b370833ecbd36f8db6cbf0d56ae0fb43243e7abb491"
PATCHED_SHA256 = "872da54a1a3a162d8e51ebef505579d066bc0fbea715b653b840793a44eccb1a"


def build_patch(original):
    """Return (patched bytes, provenance), rejecting every other input variant."""
    if hashlib.sha256(original).hexdigest() != ORIGINAL_SHA256:
        raise ValueError(
            "Unsupported SMUSH DLL; expected the original Force Commander automation fixture"
        )
    data = bytearray(original)
    u16 = lambda p: struct.unpack_from("<H", data, p)[0]
    u32 = lambda p: struct.unpack_from("<I", data, p)[0]
    put16 = lambda p, v: struct.pack_into("<H", data, p, v)
    put32 = lambda p, v: struct.pack_into("<I", data, p, v)
    pe = u32(0x3C)
    opt = pe + 24
    section_table = opt + u16(pe + 20)
    assert u16(pe + 4) == 0x14C and u16(opt) == 0x10B and u16(pe + 6) == 6
    assert u32(opt + 28) == 0x10000000
    assert u32(opt + 32) == u32(opt + 36) == 4096
    sections = [
        struct.unpack_from("<IIII", data, section_table + 40 * i + 8) for i in range(6)
    ]

    def raw(rva):
        for vs, start, size, offset in sections:
            if start <= rva < start + size:
                return offset + rva - start
        raise ValueError(hex(rva))

    new_rva = u32(opt + 56)
    new_raw = len(data)
    assert new_rva == 0x54000 and new_raw == 0x24000
    code = bytearray()
    labels = {}
    fixups = []

    def emit(hexbytes):
        code.extend(bytes.fromhex(hexbytes))

    def imm(value):
        code.extend(struct.pack("<I", value & 0xFFFFFFFF))

    def mark(name):
        labels[name] = new_rva + len(code)

    def branch(op, target):
        emit(op)
        fixups.append((len(code), target))
        imm(0)

    def get_base():
        # No absolute addresses or new relocations: EBX = runtime module base.
        emit("e8 00 00 00 00 5b 81 eb")
        imm(new_rva + len(code) - 3)

    def load_eax(rva):
        emit("8b 83")
        imm(rva)

    def push_mem(rva):
        emit("ff b3")
        imm(rva)

    def call_iat(rva):
        emit("ff 93")
        imm(rva)

    def clear(rva):
        emit("c7 83")
        imm(rva)
        imm(0)

    mark("unregister_timer")
    emit("53 56")
    get_base()  # preserve EBX/ESI
    emit("8b 74 24 0c 85 f6")  # original cdecl timer id
    branch("0f 8e", "cancel_return")
    emit("83 fe 14")
    branch("0f 8d", "cancel_return")
    emit("6a ff")
    push_mem(0x28B38)
    call_iat(0x1C020)
    emit("85 c0")
    branch("0f 84", "cancel_locked")
    emit("3d 80 00 00 00")
    branch("0f 85", "sync_failed")
    mark("cancel_locked")  # WAIT_OBJECT_0 or WAIT_ABANDONED
    emit("c1 e6 05 c7 84 33")
    imm(0x288B0)
    imm(0)
    push_mem(0x28B38)
    call_iat(0x1C01C)
    emit("85 c0")
    branch("0f 84", "sync_failed")
    mark("cancel_return")
    emit("89 f0 5e 5b c3")

    mark("stop_worker")
    emit("53")
    get_base()
    load_eax(0x28B50)
    emit("48 89 83")
    imm(0x28B50)
    branch("0f 85", "stop_return")  # retain original reference counting
    emit("6a ff")
    push_mem(0x28B30)
    call_iat(0x1C020)
    emit("85 c0")
    branch("0f 85", "sync_failed")
    for handle in [0x28B38, 0x28B30, 0x28818]:
        push_mem(handle)
        call_iat(0x1C028)
        clear(handle)
    mark("stop_return")
    emit("5b c3")

    mark("release_timer_module")
    emit("53 56")
    get_base()
    branch("e8", "stop_worker")
    emit("89 c6")  # retain the original stop return value
    load_eax(0x28810)
    emit("8b 8b")
    imm(0x288A0)
    emit("50 ff 51 0c 83 c4 04 89 f0 5e 5b c3")

    mark("sync_failed")
    # A failed wait must not continue into freeing live memory. This is a hard
    # guest failure, never a successful/skipped automation result or a retry.
    emit("68")
    imm(0xE0530001)
    call_iat(0x1C044)
    emit("0f 0b")

    for offset, target in fixups:
        struct.pack_into("<i", code, offset, labels[target] - (new_rva + offset + 4))
    assert len(code) < 4096

    sites = [
        (0x13410, "a110880210", "release_timer_module"),
        (0x13560, "a1508b0210", "stop_worker"),
        (0x13620, "8b44240485c0", "unregister_timer"),
    ]
    changes = []
    for rva, expected, label in sites:
        before = bytes.fromhex(expected)
        at = raw(rva)
        assert data[at : at + len(before)] == before
        after = (
            b"\xe9"
            + struct.pack("<i", labels[label] - (rva + 5))
            + b"\x90" * (len(before) - 5)
        )
        data[at : at + len(before)] = after
        changes.append(
            dict(
                rva=hex(rva),
                raw=at,
                before=before.hex(),
                after=after.hex(),
                target=label,
            )
        )

    # The old A1 operands are relocated by the PE loader. They are now relative
    # branches, so the two obsolete HIGHLOW entries MUST become ABSOLUTE no-ops.
    p = raw(u32(opt + 136))
    end = p + u32(opt + 140)
    neutralized = []
    while p < end:
        page, size = u32(p), u32(p + 4)
        assert size >= 8 and size % 2 == 0
        for at in range(p + 8, p + size, 2):
            value = u16(at)
            rva = page + (value & 0xFFF)
            if value >> 12 and any(
                start <= rva < start + len(bytes.fromhex(before))
                for start, before, _ in sites
            ):
                assert value >> 12 == 3 and rva in [0x13411, 0x13561]
                put16(at, value & 0xFFF)
                neutralized.append(dict(raw=at, rva=hex(rva), before=value))
        p += size
    assert len(neutralized) == 2

    header = section_table + 6 * 40
    assert data[header : header + 40] == bytes(40)
    data[header : header + 40] = struct.pack(
        "<8sIIIIIIHHI",
        b".bwfix\0\0",
        len(code),
        new_rva,
        4096,
        new_raw,
        0,
        0,
        0,
        0,
        0x60000020,
    )
    put16(pe + 6, 7)
    put32(opt + 4, u32(opt + 4) + 4096)
    put32(opt + 56, new_rva + 4096)
    put32(opt + 64, 0)
    data.extend(code + bytes(4096 - len(code)))
    # Standard PE checksum, excluding its own (currently zero) field.
    checksum = 0
    for at in range(0, len(data), 2):
        checksum += u16(at)
        checksum = (checksum & 0xFFFF) + (checksum >> 16)
    checksum = (checksum & 0xFFFF) + (checksum >> 16)
    put32(opt + 64, checksum + len(data))

    patched = bytes(data)
    if hashlib.sha256(patched).hexdigest() != PATCHED_SHA256:
        raise ValueError("Generated patch differs from the expected candidate")
    provenance = dict(
        scope="Force Commander automation fixture ONLY",
        source_sha256=ORIGINAL_SHA256,
        output_sha256=PATCHED_SHA256,
        source_size=len(original),
        output_size=len(patched),
        new_section_rva=hex(new_rva),
        code_size=len(code),
        entry_points={name: hex(value) for name, value in labels.items()},
        sites=changes,
        neutralized_relocations=neutralized,
    )
    return patched, provenance


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--original", required=True, type=Path)
    parser.add_argument(
        "--output",
        required=True,
        type=Path,
        help="New automation-only DLL copy; existing files are never overwritten",
    )
    args = parser.parse_args()
    metadata = args.output.with_suffix(args.output.suffix + ".patch.json")
    if args.output.exists() or metadata.exists():
        parser.error(
            "Output or provenance already exists; choose a new automation fixture path"
        )
    patched, provenance = build_patch(args.original.read_bytes())
    with args.output.open("xb") as f:
        f.write(patched)
    with metadata.open("x", encoding="utf-8") as f:
        json.dump(provenance, f, indent=2)
        f.write("\n")
    print(json.dumps(provenance))


if __name__ == "__main__":
    main()
