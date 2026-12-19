/*
 * Copyright (C) 2026 The BoxedWine Team
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "boxedwine.h"
#include "testCPU.h"

#ifdef BOXEDWINE_WASM_JIT
#include "../../emulation/cpu/wasm/wasmLutLoop.h"
#include <vector>

extern "C" void boxedwine_lut_loop(int on);

namespace {

struct LutCase {
    const char* name;
    U32 src, dst, table, bound;  // heap offsets; table is the map's first byte
    S32 i0, end;
    bool expectHelper;
};

constexpr U32 kImage = 0x8000;

void emitMov(U32 reg, U32 value) {
    testPushCode8(0xb8 + reg);
    testPushCode32(value);
}

// Reference: the guest loop, run on a copy of the heap.
void reference(std::vector<U8>& m, const LutCase& c, U32 regs[8], U32& flags) {
    U32 eax = (U32)c.i0, ebx = c.src - (U32)c.i0, edx = c.dst, esi = c.table - 0x4c, edi = c.bound - 8, ecx = 0;
    S32 bound;
    do {
        edx += 1;
        ecx = m[ebx + eax];
        ecx = m[esi + ecx + 0x4c];
        m[edx - 1] = (U8)ecx;
        eax += 1;
        memcpy(&bound, &m[edi + 8], 4);
    } while (bound > (S32)eax);
    const U32 d = (U32)bound, s = eax, r = d - s;
    flags = (d < s ? CF : 0) | (r == 0 ? ZF : 0) | ((r & 0x80000000) ? SF : 0) |
        ((((d ^ s) & (d ^ r)) & 0x80000000) ? OF : 0);
    regs[0] = eax; regs[1] = ecx; regs[2] = edx; regs[3] = ebx; regs[6] = esi; regs[7] = edi;
}

void runCase(const LutCase& c, U32 pass, bool helperOn, bool constants, bool twoTemps) {
    testNewInstruction(0);
    auto& ctx = testContext();
    CPU* cpu = ctx.cpu;
    KMemory* mem = ctx.memory;
    std::vector<U8> image(kImage);
    for (U32 n = 0; n < kImage; ++n) image[n] = (U8)(n * 37 + 11 + pass);
    // Table entries: x -> 255 - x, rotated by pass, so any skipped store shows.
    for (U32 n = 0; n < 256; ++n) image[c.table + n] = (U8)(255 - n + pass);
    memcpy(&image[c.bound], &c.end, 4);
    for (U32 n = 0; n < kImage; ++n) mem->writeb(TEST_HEAP_ADDRESS + n, image[n]);

    if (constants) {
        emitMov(0, (U32)c.i0);
        emitMov(3, c.src - (U32)c.i0);
        emitMov(2, c.dst);
        emitMov(6, c.table - 0x4c);
        emitMov(7, c.bound - 8);
    } else {
        cpu->reg[0].u32 = (U32)c.i0;
        cpu->reg[3].u32 = c.src - (U32)c.i0;
        cpu->reg[2].u32 = c.dst;
        cpu->reg[6].u32 = c.table - 0x4c;
        cpu->reg[7].u32 = c.bound - 8;
    }
    const U32 head = ctx.codeIp;
    testPushCode8(0x83); testPushCode8(0xc2); testPushCode8(0x01);                         // add edx,1
    if (twoTemps) {
        // Source byte and table value in different registers (gcc 15).
        testPushCode8(0x0f); testPushCode8(0xb6); testPushCode8(0x2c); testPushCode8(0x03);   // movzx ebp,byte [ebx+eax]
        testPushCode8(0x0f); testPushCode8(0xb6); testPushCode8(0x4c); testPushCode8(0x2e); testPushCode8(0x4c); // movzx ecx,byte [esi+ebp+0x4c]
    } else {
        testPushCode8(0x0f); testPushCode8(0xb6); testPushCode8(0x0c); testPushCode8(0x03);   // movzx ecx,byte [ebx+eax]
        testPushCode8(0x0f); testPushCode8(0xb6); testPushCode8(0x4c); testPushCode8(0x0e); testPushCode8(0x4c); // movzx ecx,byte [esi+ecx+0x4c]
    }
    testPushCode8(0x88); testPushCode8(0x4a); testPushCode8(0xff);                         // mov [edx-1],cl
    testPushCode8(0x83); testPushCode8(0xc0); testPushCode8(0x01);                         // add eax,1
    testPushCode8(0x39); testPushCode8(0x47); testPushCode8(0x08);                         // cmp [edi+8],eax (DS; ebp would use SS)
    testPushCode8(0x7f); testPushCode8((U8)(head - (ctx.codeIp + 1)));                   // jg head
    testPushCode8(0x9c); testPushCode8(0x5d);                                              // pushfd; pop ebp

    const U64 before = wasmLutLoopTestIterations();
    testRunCPU();
    const U64 helped = wasmLutLoopTestIterations() - before;

    U32 regs[8] = {}, flags = 0;
    reference(image, c, regs, flags);
    for (U8 r : {0, 1, 2, 3, 6, 7}) {
        if (cpu->reg[r].u32 != regs[r]) {
            testFail("WASM LUT loop %s pass %u: reg %u is %x, expected %x", c.name, pass, r, cpu->reg[r].u32, regs[r]);
        }
    }
    if ((cpu->reg[5].u32 ^ flags) & (CF | ZF | SF | OF)) {
        testFail("WASM LUT loop %s pass %u: flags %x, expected %x", c.name, pass, cpu->reg[5].u32, flags);
    }
    for (U32 n = 0; n < kImage; ++n) {
        if (mem->readb(TEST_HEAP_ADDRESS + n) != image[n]) {
            testFail("WASM LUT loop %s pass %u: byte %x is %x, expected %x", c.name, pass, n,
                mem->readb(TEST_HEAP_ADDRESS + n), image[n]);
            break;
        }
    }
    // The first pass may run before the block is compiled.
#ifndef BOXEDWINE_WASM_JIT_FORCE_PERSISTENCE
    if (helperOn && pass && c.expectHelper && !helped) {
        testFail("WASM LUT loop %s: helper did not run", c.name);
    }
#else
    (void)helped;
#endif
}

} // namespace

void testWasmJitLutLoop() {
    const LutCase cases[] = {
        {"negative start", 0x100, 0x1000, 0x3000, 0x80, -20, 300, true},
        {"row", 0x100, 0x1000, 0x3000, 0x80, 0, 640, true},
        {"once", 0x100, 0x1000, 0x3000, 0x80, 7, 7, false},
        {"before start", 0x100, 0x1000, 0x3000, 0x80, 9, -4, false},
        {"two", 0x100, 0x1000, 0x3000, 0x80, 0, 2, true},
        {"page crossing", 0xff0, 0x1ff8, 0x6000, 0x80, 0, 4200, true},
        {"table across pages", 0x100, 0x5000, 0x2f80, 0x80, 0, 1000, true},
        {"in place", 0x1000, 0x1000, 0x3000, 0x80, 0, 900, true},
        {"overlap forward", 0x1000, 0x1001, 0x3000, 0x80, 0, 900, true},
        {"overlap back", 0x1001, 0x1000, 0x3000, 0x80, 0, 900, true},
        {"store hits bound", 0x100, 0x1000, 0x3000, 0x1100, 0, 0x7fffffff, false},
        {"store hits table", 0x100, 0x3080, 0x3000, 0x80, 0, 300, false},
    };
    // Off first: the compiled loop alone must match the reference too.
    for (bool helperOn : {false, true}) {
        boxedwine_lut_loop(helperOn ? 1 : 0);
        wasmLutLoopTestSetMatch(helperOn);
        for (const auto& c : cases) {
            // Registers from CPU state, and from constants in the same block.
            for (bool constants : {false, true}) for (bool twoTemps : {false, true}) {
                for (U32 pass = 0; pass < 3; ++pass) runCase(c, pass, helperOn, constants, twoTemps);
            }
        }
    }
    boxedwine_lut_loop(1);  // logs the helper's counts, leaves it on
}
#endif
