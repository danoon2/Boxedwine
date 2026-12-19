/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#include "boxedwine.h"

#ifdef BOXEDWINE_WASM_JIT
#include "../../softmmu/kmemory_soft.h"
#include "wasmLutLoop.h"
#include <atomic>
#include <mutex>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace {

struct Ea {
    U8 seg, base, index, scale;
    U32 disp;
    bool operator==(const Ea& o) const {
        return seg == o.seg && base == o.base && index == o.index && scale == o.scale && disp == o.disp;
    }
};

struct LutLoopDesc {
    U8 d, i, t;
    Ea src, table, dst, bound;  // table.index is t; dst.base is d
    bool operator==(const LutLoopDesc& o) const {
        return d == o.d && i == o.i && t == o.t && src == o.src && table == o.table &&
            dst == o.dst && bound == o.bound;
    }
};

constexpr int kMaxDescs = 64;
LutLoopDesc g_descs[kMaxDescs];
std::atomic<int> g_descCount{0};
std::mutex g_descMutex;

std::atomic<bool> g_enabled{true};
std::atomic<bool> g_matchEnabled{true};
std::atomic<U64> g_calls{0}, g_iterations{0}, g_bails{0}, g_totalIterations{0};

Ea eaOf(DecodedOp* op) {
    return Ea{op->base, op->rm, op->sibIndex, op->sibScale, op->data.disp};
}

inline bool usesReg(const Ea& ea, U8 reg) {
    return ea.base == reg || ea.index == reg;
}

inline U32 eaAddress(CPU* cpu, const Ea& ea) {
    return cpu->seg[ea.seg].address + cpu->reg[ea.base].u32 + (cpu->reg[ea.index].u32 << ea.scale) + ea.disp;
}

bool plain(DecodedOp* op) {
    return op && !op->lock && !op->repZero && !op->repNotZero && !op->ea16;
}

int registerDesc(const LutLoopDesc& desc) {
    int count = g_descCount.load(std::memory_order_acquire);
    for (int n = 0; n < count; ++n) if (g_descs[n] == desc) return n;
    std::lock_guard<std::mutex> lock(g_descMutex);
    count = g_descCount.load(std::memory_order_relaxed);
    for (int n = 0; n < count; ++n) if (g_descs[n] == desc) return n;
    if (count == kMaxDescs) return -1;
    g_descs[count] = desc;
    g_descCount.store(count + 1, std::memory_order_release);
    return count;
}

// Host pointer for a readable/writable RAM page, or null.
inline U8* ramPage(KMemoryData* pages, U32 address, bool write) {
    const MMU& mmu = pages->mmu[address >> K_PAGE_SHIFT];
    if (write ? !mmu.canWriteRam : !mmu.canReadRam) return nullptr;
    return ramPageGet((RamPage)mmu.ramIndex);
}

inline bool hostOverlap(const U8* a, U32 aLen, const U8* b, U32 bLen) {
    return a < b + bLen && b < a + aLen;
}

} // namespace

bool wasmLutLoopMatch(DecodedOp* head, U32 headEip, U32 lastOpEip, WasmLutLoopMatch& match) {
    if (!g_matchEnabled.load(std::memory_order_relaxed)) return false;
    DecodedOp* ops[7];
    U32 eip = headEip;
    DecodedOp* cur = head;
    for (int n = 0; n < 7; ++n) {
        if (!plain(cur) || eip > lastOpEip) return false;
        ops[n] = cur;
        eip += cur->len;
        cur = cur->next;
    }
    // ops[6]'s fall-through eip is now `eip`.
    if (ops[0]->inst != AddR32I32 || ops[0]->imm != 1) return false;
    if (ops[1]->inst != MovGdXzE8 || ops[2]->inst != MovGdXzE8) return false;
    if (ops[3]->inst != MovE8R8 || ops[4]->inst != AddR32I32 || ops[4]->imm != 1) return false;
    if (ops[5]->inst != CmpE32R32 || ops[6]->inst != JumpNLE) return false;
    if (eip + ops[6]->imm != headEip) return false;

    LutLoopDesc desc{};
    desc.d = ops[0]->reg;
    desc.i = ops[4]->reg;
    desc.t = ops[1]->reg;
    if (desc.d >= 8 || desc.i >= 8 || desc.t >= 4) return false;
    if (desc.d == desc.i || desc.d == desc.t || desc.i == desc.t) return false;
    if (desc.i == 4 || desc.d == 4) return false;  // never esp

    // Source: i appears once, unscaled; the other register is loop-invariant.
    desc.src = eaOf(ops[1]);
    if (desc.src.base == desc.i) {
        if (desc.src.index == desc.i || desc.src.index == desc.d || desc.src.index == desc.t) return false;
    } else if (desc.src.index == desc.i && desc.src.scale == 0) {
        if (desc.src.base == desc.d || desc.src.base == desc.t) return false;
    } else {
        return false;
    }

    // Table: indexed by t, unscaled; base is loop-invariant.
    if (ops[2]->reg != desc.t) return false;
    desc.table = eaOf(ops[2]);
    if (desc.table.index == desc.t && desc.table.scale == 0) {
        if (desc.table.base == desc.t || desc.table.base == desc.d || desc.table.base == desc.i) return false;
    } else if (desc.table.base == desc.t && desc.table.scale == 0) {
        // Normalise so index is t.
        std::swap(desc.table.base, desc.table.index);
        if (desc.table.base == desc.t || desc.table.base == desc.d || desc.table.base == desc.i) return false;
    } else {
        return false;
    }

    // Store: [d + disp], byte register t (low byte).
    if (ops[3]->reg != desc.t) return false;
    desc.dst = eaOf(ops[3]);
    if (desc.dst.base != desc.d || desc.dst.index != 8) return false;

    // Bound: cmp dword [loop-invariant ea], i.
    if (ops[5]->reg != desc.i) return false;
    desc.bound = eaOf(ops[5]);
    if (usesReg(desc.bound, desc.d) || usesReg(desc.bound, desc.i) || usesReg(desc.bound, desc.t)) return false;

    int index = registerDesc(desc);
    if (index < 0) return false;
    match.index = index;
    match.regs = 0;
    const U8 regs[] = {desc.d, desc.i, desc.src.base, desc.src.index, desc.table.base, desc.bound.base, desc.bound.index};
    for (U8 r : regs) if (r < 8) match.regs |= 1u << r;
    match.written = (1u << desc.d) | (1u << desc.i);
    return true;
}

void wasmLutLoopRun(CPU* cpu, U32 index) {
    if (!g_enabled.load(std::memory_order_relaxed) || cpu->debugTrapActive) return;
    const LutLoopDesc& desc = g_descs[index];
    g_calls.fetch_add(1, std::memory_order_relaxed);
    KMemoryData* pages = getMemData(cpu->memory);

    const U32 boundAddress = eaAddress(cpu, desc.bound);
    if ((boundAddress & K_PAGE_MASK) > K_PAGE_SIZE - 4) { g_bails.fetch_add(1, std::memory_order_relaxed); return; }
    U8* boundPage = ramPage(pages, boundAddress, false);
    if (!boundPage) { g_bails.fetch_add(1, std::memory_order_relaxed); return; }
    const U8* boundHost = boundPage + (boundAddress & K_PAGE_MASK);
    S32 bound;
    memcpy(&bound, boundHost, 4);
    const S32 i0 = (S32)cpu->reg[desc.i].u32;
    if (bound <= i0) return;
    // Leave the final iteration for the compiled loop.
    U32 remaining = (U32)((S64)bound - (S64)i0) - 1;
    if (!remaining) return;

    // The table is constant only while the stores miss it; copy it once.
    const U32 tableAddress = eaAddress(cpu, Ea{desc.table.seg, desc.table.base, 8, 0, desc.table.disp});
    U8* tableLow = ramPage(pages, tableAddress, false);
    U8* tableHigh = ramPage(pages, tableAddress + 255, false);
    if (!tableLow || !tableHigh) { g_bails.fetch_add(1, std::memory_order_relaxed); return; }
    const U32 tableOffset = tableAddress & K_PAGE_MASK;
    const U32 lowLen = std::min<U32>(256, K_PAGE_SIZE - tableOffset);
    const U8* tableLowHost = tableLow + tableOffset;
    const U8* tableHighHost = tableHigh;
    U8 table[256];
    memcpy(table, tableLowHost, lowLen);
    if (lowLen < 256) memcpy(table + lowLen, tableHighHost, 256 - lowLen);

    U32 done = 0;
    while (remaining) {
        const U32 src = eaAddress(cpu, desc.src);
        // The store follows `add d, 1`.
        const U32 dst = cpu->seg[desc.dst.seg].address + cpu->reg[desc.d].u32 + 1 + desc.dst.disp;
        U8* srcPage = ramPage(pages, src, false);
        U8* dstPage = ramPage(pages, dst, true);
        if (!srcPage || !dstPage) break;
        U32 count = std::min<U32>(remaining, std::min<U32>(K_PAGE_SIZE - (src & K_PAGE_MASK), K_PAGE_SIZE - (dst & K_PAGE_MASK)));
        const U8* s = srcPage + (src & K_PAGE_MASK);
        U8* t = dstPage + (dst & K_PAGE_MASK);
        if (hostOverlap(t, count, boundHost, 4) || hostOverlap(t, count, tableLowHost, lowLen) ||
                (lowLen < 256 && hostOverlap(t, count, tableHighHost, 256 - lowLen))) {
            break;
        }
        // Byte order matches the guest loop, so an in-place or overlapping
        // source still sees earlier stores.
        for (U32 k = 0; k < count; ++k) t[k] = table[s[k]];
        cpu->reg[desc.d].u32 += count;
        cpu->reg[desc.i].u32 += count;
        remaining -= count;
        done += count;
    }
    if (remaining) g_bails.fetch_add(1, std::memory_order_relaxed);
    g_iterations.fetch_add(done, std::memory_order_relaxed);
    g_totalIterations.fetch_add(done, std::memory_order_relaxed);
}

void wasmLutLoopTestSetMatch(bool on) {
    g_matchEnabled.store(on);
}

U64 wasmLutLoopTestIterations() {
    return g_totalIterations.load();
}

#ifdef __EMSCRIPTEN__
extern "C" EMSCRIPTEN_KEEPALIVE void boxedwine_lut_loop(int on) {
    if (on >= 0) g_enabled.store(on != 0, std::memory_order_relaxed);
    emscripten_log(EM_LOG_CONSOLE, "lut loop: %s, %d loops, %llu calls, %llu iterations, %llu bails",
        g_enabled.load() ? "on" : "off", g_descCount.load(),
        (unsigned long long)g_calls.exchange(0), (unsigned long long)g_iterations.exchange(0),
        (unsigned long long)g_bails.exchange(0));
}
#endif

#endif
