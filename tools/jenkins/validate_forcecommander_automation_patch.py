"""Execute the real x86 entry points in Unicorn, with controlled Win32 imports.

This checks ABI, relocation and teardown order locally without launching a game
or adding any workload to a CI worker. Real Wine/thread tests remain separate.
"""

from pathlib import Path
import argparse, hashlib, json, struct
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import *
from patch_forcecommander_automation import build_patch, PATCHED_SHA256


def load(data, base):
    u16 = lambda p: struct.unpack_from("<H", data, p)[0]
    u32 = lambda p: struct.unpack_from("<I", data, p)[0]
    pe = u32(0x3C)
    opt = pe + 24
    st = opt + u16(pe + 20)
    image = bytearray(u32(opt + 56))
    image[: u32(opt + 60)] = data[: u32(opt + 60)]
    for i in range(u16(pe + 6)):
        vs, rva, size, raw = struct.unpack_from("<IIII", data, st + 40 * i + 8)
        image[rva : rva + size] = data[raw : raw + size]
    p = u32(opt + 136)
    end = p + u32(opt + 140)
    while p < end:
        page, size = struct.unpack_from("<II", image, p)
        for off in range(p + 8, p + size, 2):
            item = struct.unpack_from("<H", image, off)[0]
            if item >> 12 == 3:
                addr = page + (item & 0xFFF)
                value = struct.unpack_from("<I", image, addr)[0]
                struct.pack_into(
                    "<I", image, addr, (value + base - u32(opt + 28)) & 0xFFFFFFFF
                )
            else:
                assert item >> 12 == 0
        p += size
    return image


def execute(data, base, entry, arg=1, refs=1, wait_result=0, release_result=1):
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    im = load(data, base)
    uc.mem_map(base, len(im))
    uc.mem_write(base, bytes(im))
    stack = 0x60008000
    end = 0x50000F00
    stubs = 0x50000000
    uc.mem_map(0x60000000, 0x10000)
    uc.mem_map(stubs, 0x1000)

    def put(address, value):
        uc.mem_write(address, struct.pack("<I", value & 0xFFFFFFFF))

    def get(address):
        return struct.unpack("<I", uc.mem_read(address, 4))[0]

    functions = {
        stubs: ("wait", 2),
        stubs + 16: ("release_mutex", 1),
        stubs + 32: ("close", 1),
        stubs + 48: ("exit", 1),
        stubs + 64: ("release_memory", 1),
    }
    for rva, address in [
        (0x1C020, stubs),
        (0x1C01C, stubs + 16),
        (0x1C028, stubs + 32),
        (0x1C044, stubs + 48),
    ]:
        put(base + rva, address)
    put(base + 0x288A0, stubs + 0x400)
    put(stubs + 0x40C, stubs + 64)
    put(base + 0x28810, 0xABC)
    for rva, value in [
        (0x28B38, 0x501),
        (0x28B30, 0x502),
        (0x28818, 0x503),
        (0x28B50, refs),
    ]:
        put(base + rva, value)
    if 0 < arg < 20:
        put(base + 0x288B0 + arg * 32, 0x12345678)
    put(stack, end)
    put(stack + 4, arg)
    uc.reg_write(UC_X86_REG_ESP, stack)
    saved = {
        UC_X86_REG_EBX: 0xB1B1B1B1,
        UC_X86_REG_ESI: 0x51515151,
        UC_X86_REG_EDI: 0xD1D1D1D1,
        UC_X86_REG_EBP: 0xBEBEBEBE,
    }
    for reg, value in saved.items():
        uc.reg_write(reg, value)
    events = []
    terminated = []

    def hook(engine, address, size, context):
        if address not in functions:
            return
        name, argc = functions[address]
        sp = engine.reg_read(UC_X86_REG_ESP)
        args = [get(sp + 4 + i * 4) for i in range(argc)]
        events.append([name, *args])
        if name == "exit":
            terminated.append(args[0])
            engine.emu_stop()
            return
        if name == "wait":
            result = wait_result
        elif name == "release_mutex":
            result = release_result
        elif name == "release_memory":
            result = 7
        else:
            result = 1
        engine.reg_write(UC_X86_REG_EAX, result)
        engine.reg_write(
            UC_X86_REG_ESP, sp + 4 + (0 if name == "release_memory" else argc * 4)
        )
        engine.reg_write(UC_X86_REG_EIP, get(sp))

    uc.hook_add(UC_HOOK_CODE, hook)
    uc.emu_start(base + entry, end, count=2000)
    if not terminated:
        assert uc.reg_read(UC_X86_REG_EIP) == end, "Did not return"
        assert uc.reg_read(UC_X86_REG_ESP) == stack + 4, "cdecl stack imbalance"
        assert all(
            uc.reg_read(reg) == value for reg, value in saved.items()
        ), "callee-saved register corrupted"
    return dict(
        eax=uc.reg_read(UC_X86_REG_EAX),
        events=events,
        terminated=terminated,
        refs=get(base + 0x28B50),
        slot=get(base + 0x288B0 + arg * 32) if 0 < arg < 20 else None,
    )


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--original", required=True, type=Path)
parser.add_argument("--report", type=Path)
args = parser.parse_args()
original = args.original.read_bytes()
candidate, metadata = build_patch(original)
assert hashlib.sha256(candidate).hexdigest() == PATCHED_SHA256
for invalid in [b"", candidate, original[:-1] + bytes([original[-1] ^ 1])]:
    try:
        build_patch(invalid)
    except ValueError:
        pass
    else:
        raise AssertionError("Unexpected source accepted")
rows = []
for base in [0x10000000, 0x310000, 0x22000000]:
    for arg in [-1, 0, 1, 19, 20]:
        before = execute(original, base, 0x13620, arg=arg)
        after = execute(candidate, base, 0x13620, arg=arg)
        assert after["eax"] == before["eax"] and not after["terminated"]
        assert after["events"] == (
            [["wait", 0x501, 0xFFFFFFFF], ["release_mutex", 0x501]]
            if 0 < arg < 20
            else []
        )
        assert after["slot"] == before["slot"]
        rows.append(dict(base=hex(base), case="cancel-" + str(arg), passed=True))
    for refs in [0, 1, 2]:
        before = execute(original, base, 0x13560, refs=refs)
        after = execute(candidate, base, 0x13560, refs=refs)
        assert (
            after["eax"] == before["eax"]
            and after["refs"] == before["refs"]
            and not after["terminated"]
        )
        assert after["events"] == (
            [
                ["wait", 0x502, 0xFFFFFFFF],
                ["close", 0x501],
                ["close", 0x502],
                ["close", 0x503],
            ]
            if refs == 1
            else []
        )
        rows.append(
            dict(base=hex(base), case="stop-refcount-" + str(refs), passed=True)
        )
    before = execute(original, base, 0x13410)
    after = execute(candidate, base, 0x13410)
    assert before["events"][0] == ["release_memory", 0xABC]
    assert after["events"] == [
        ["wait", 0x502, 0xFFFFFFFF],
        ["close", 0x501],
        ["close", 0x502],
        ["close", 0x503],
        ["release_memory", 0xABC],
    ]
    assert after["eax"] == before["eax"] and not after["terminated"]
    rows.append(dict(base=hex(base), case="release-memory-after-join", passed=True))
    abandoned = execute(candidate, base, 0x13620, wait_result=0x80)
    assert (
        abandoned["slot"] == 0
        and not abandoned["terminated"]
        and abandoned["events"][-1][0] == "release_mutex"
    )
    rows.append(dict(base=hex(base), case="abandoned-mutex", passed=True))
    for entry in [0x13620, 0x13560, 0x13410]:
        error = execute(candidate, base, entry, wait_result=0xFFFFFFFF)
        assert error["terminated"] == [0xE0530001] and all(
            e[0] not in ["close", "release_memory", "release_mutex"]
            for e in error["events"]
        )
        rows.append(dict(base=hex(base), case="failed-wait-" + hex(entry), passed=True))
    error = execute(candidate, base, 0x13620, release_result=0)
    assert error["terminated"] == [0xE0530001]
    rows.append(dict(base=hex(base), case="failed-mutex-release", passed=True))

# Ensure the return-value checks detect a real instruction-level regression.
# These copies are executed only by Unicorn, never written as game DLLs.
for label, entry in [("cancel_return", 0x13620), ("release_timer_module", 0x13410)]:
    mutated = bytearray(candidate)
    offset = 0x24000 + int(metadata["entry_points"][label], 16) - 0x54000
    if label == "release_timer_module":
        end = 0x24000 + int(metadata["entry_points"]["sync_failed"], 16) - 0x54000
        offset = mutated.index(bytes.fromhex("89 f0 5e 5b c3"), offset, end)
    assert mutated[offset : offset + 2] == bytes.fromhex("89 f0")
    mutated[offset : offset + 2] = bytes.fromhex("31 c0")
    assert (
        execute(bytes(mutated), 0x310000, entry)["eax"]
        != execute(original, 0x310000, entry)["eax"]
    )
proof = dict(
    passed=True,
    cases=rows,
    checks=len(rows),
    abi_negative_controls=2,
    rejected_inputs=3,
    candidate_sha256=hashlib.sha256(candidate).hexdigest(),
    actual_wine_threads_tested=False,
)
if args.report:
    with args.report.open("x") as f:
        json.dump(proof, f, indent=2)
        f.write("\n")
print(json.dumps({k: v for k, v in proof.items() if k != "cases"}))
