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

/*
 * JitWasmCodeGen: Boxedwine JIT backend that emits WebAssembly bytecode.
 *
 * Design overview
 * ---------------
 * Each compiled basic block first becomes a raw one-function WASM module. Depending on its origin and runtime policy, that module is either compiled and installed standalone or merged with other modules into a bounded runtime group. The resulting function export is added to Emscripten's wasmTable and its table index is stored in DecodedOp::pfnJitCode. Subsequent calls go through wasmStartJITOp(), which reads that index and calls the function.
 *
 * Register model
 * --------------
 * WASM has no native register file.  We use WASM *local variables* as the
 * JIT register file and scratch space:
 *
 *   local 0   : function parameter — cpu_ptr (i32, pointer into linear memory)
 *   local 1   : function parameter — reloc_base (i32, the block's relocation
 *               slot array; 0 when the caller has none)
 *   locals 2-9 : GP registers eax–edi (loaded from CPU struct on first use,
 *                written back to CPU struct on block exit / sync)
 *   locals 10-13: segment base addresses cs, ds, ss, es
 *   locals 14-45: i32 scratch temporaries
 *   local 46: i64 scratch
 *   locals 47-54: f64 scratch temporaries for JitFPU
 *   locals 55-66: v128 scratch temporaries for JitMMX/MMX
 *   local 67: bounded direct-loop iteration budget
 *   locals 68-75: cached XMM registers (v128), loaded lazily and written on sync
 *   locals 76-83: cached x87 values (f64)
 *   locals 84-91: cached x87 tags (i32); local 92: x87 TOP at region entry
 *   locals 93-100: loop-carried x87 double-valid flags (i32)
 *
 * The JitReg::hardwareReg() field stores the WASM local variable index.
 * Emulated register n maps to local n+2 (so eax=2, ecx=3, ..., edi=9).
 *
 * CPU state access
 * ----------------
 * The CPU struct lives in Emscripten linear memory.  All reads/writes use
 * i32.load / i32.store with the cpu_ptr as base and the field's offsetof()
 * as the static offset.  Helper C++ functions are imported via the function
 * table for operations that are impractical to inline (memory read/write,
 * complex flags, etc.).
 *
 * Inline TLB (emulated memory)
 * ----------------------------
 * For plain emulated reads and writes, JitWasmCodeGen::read and ::write
 * inline a TLB fast path before the helper call:
 *
 *   entry = wasm{Read,Write}PageBase[addr >> 12]
 *   if (entry == 0 || (addr & 0xfff) > 0x1000 - width) {
 *       slow: existing helper-based load/store
 *   } else {
 *       i32.load{8u,16u,_}  (entry + (addr & K_PAGE_MASK))   // read
 *       i32.store{8,16,_}   (entry + (addr & K_PAGE_MASK), value)  // write
 *   }
 *
 * The boundary check is omitted for b8 (every byte is in some page).
 * The arrays live in KMemoryData (BOXEDWINE_WASM_JIT-gated, ~8 MB total);
 * each entry is the 32-bit linear-memory offset of the page's RAM start,
 * or 0 if the page can't be directly accessed (CodePage, on-demand,
 * permission-denied). They're populated in onPageChanged alongside the
 * existing readCache/writeCache.
 *
 * SMC bailout is preserved by construction: CodePage::canWriteRam is
 * false, so wasmWritePageBase[CodePage] == 0, so writes that could land
 * on the active block always slow-path through the bailout-checking
 * helper.
 *
 * The RMW path (readWriteMem) uses the writable-page table for its fast
 * path. Its helper path validates write permission before invoking the
 * modification callback so faulting operations remain restartable.
 *
 * Ops still routed through emulateSingleOp
 * ----------------------------------------
 * The dynamic_* overrides further down, and a few backend helper stubs in
 * jitWasmCodeGen.cpp, hand certain instructions to the normal CPU
 * interpreter via emulateSingleOp() instead of inlining them. Each fallback
 * exists for a specific reason; if you remove one, understand which
 * constraint it papered over before doing so.
 *
 *   popSeg16/popSeg32           The interpreter updates the segment at
 *                               runtime, but later instructions in the same
 *                               compiled block must see hasSetSeg[reg] at
 *                               compile time so they use a runtime segment
 *                               address instead of a flat address.
 *
 *   rol/ror b8 + b16 with       Narrow rotates inline when flags are not
 *   CF/OF needed                needed. When CF/OF are live, the shared
 *                               dynamic op still falls back to preserve the
 *                               exact flag behavior.
 *
 *   rcl/rcr (all widths)        Need lazy CF chaining across the
 *                               carry-fold; no native WASM equivalent
 *                               and the helper-based codegen the base
 *                               class uses doesn't synthesize it.
 *
 *   imul r8/r16, imul m8/m16   Narrow one-operand IMUL needs signed
 *                               width-sensitive CF/OF handling that the
 *                               WASM backend does not sign-extend yet.
 *
 *   16-bit two/three-operand    The result path works, but the shared
 *   imul                        overflow-flag path has the same narrow
 *                               signed-width issue.
 *
 *   div/idiv b8 + b16           Need the #DE trap on zero/overflow. The
 *                               32-bit forms are implemented with explicit
 *                               guards; narrow forms still route the whole
 *                               op through the interpreter.
 *
 *   guarded div/idiv b32        Divisor-zero / quotient-overflow (and
 *                               IDIV INT64_MIN / -1) paths intentionally
 *                               fall back so exact #DE behavior is kept.
 *
 *   xadd memory8/16 forms       Narrow memory RMW is not currently worth
 *                               the extra WASM plumbing; memory32 and
 *                               register forms are emitted.
 *
 *   cmpxchg memory8/16          Narrow memory RMW needs careful conditional
 *                               write and flag handling; memory32 and
 *                               register forms are emitted.
 *
 *   cmpxchg8b                   64-bit compare/update, flags, memory RMW,
 *                               and lock semantics make this higher risk
 *                               than the current low fallback count merits.
 *
 *   pushA / popA                Multi-register stack sequences. Routing
 *                               through the interpreter preserves the exact
 *                               per-op stack behavior without duplicating
 *                               helper logic here.
 *
 * Build-time defines (all opt-in via GCC_EXTRA_FLAGS unless noted)
 * ----------------------------------------------------------------
 * Every gate below is deliberate — diagnostics and verification tools, not
 * feature toggles. Failed-experiment defines are not kept in this code; the
 * experiment history lives on the parked experiment branches (their
 * docs/Wasm-JIT-*.md notes are not on master). Build and test steps are in
 * project/emscripten/buildInstructions.md.
 *
 *   BOXEDWINE_WASM_JIT          The backend itself (jit / multiThreadedJit /
 *                               testJit targets in project/emscripten).
 *
 *   BOXEDWINE_WASM_LOOP_MEMORY  ST only. Bit 0 caches invariant addresses,
 *                               bit 1 caches sequential page translations,
 *                               bit 2 caches byte-indexed table translations,
 *                               bit 3 carries narrow moves in loop locals,
 *                               bit 4 batches straight-line loop accounting,
 *                               bit 5 versions loops with fully guarded RAM,
 *                               bit 6 sizes loop budgets using the scheduler
 *                               and the available RAM ranges,
 *                               bit 7 hoists non-aliasing invariant loads,
 *                               bit 8 converts unit-stride CMP/Jcc loops
 *                               to bounded counted loops.
 *                               Set to 0 to disable all nine optimizations.
 *
 *   BOXEDWINE_WASM_JIT_FORCE_PERSISTENCE
 *                               Latches record/replay persistence on from
 *                               startup so the CPU test suite exercises the
 *                               relocatable codegen and module-cache paths
 *                               (see the comment at g_wasmJitPersistenceActive
 *                               in jitWasmCodeGen.cpp).
 *
 *   BOXEDWINE_WASM_JIT_LOCK_STATS
 *                               MT only: counts lock-prefixed ops executed
 *                               natively vs in the interpreter, per
 *                               instruction, logged to the browser console
 *                               every 5 s (wasmJitLockStats.h).
 *
 *   BOXEDWINE_NO_DIRECT_NORMAL_DISPATCH
 *                               (platformBoxedwine.h, non-JIT builds.)
 *                               Disables the interpreter's switch/MUSTTAIL
 *                               dispatcher so its contribution can be
 *                               measured in isolation — the diagnostic that
 *                               sized the MT dispatcher win.
 */

#ifndef __JIT_WASM_CODE_GEN_H__
#define __JIT_WASM_CODE_GEN_H__

#ifdef BOXEDWINE_WASM_JIT

#include "../jit/jitSSE.h"
#include "wasmEmitter.h"
#include <array>

#if !defined(BOXEDWINE_MULTI_THREADED) && !defined(BOXEDWINE_WASM_LOOP_MEMORY)
#define BOXEDWINE_WASM_LOOP_MEMORY 511
#endif

// Number of WASM locals used as GP register slots (eax-edi = 8).
static constexpr U32 WASM_GP_LOCAL_COUNT  = 8;
// Index of the cpu_ptr parameter local (first function parameter).
static constexpr U32 WASM_CPU_LOCAL       = 0;
// The second argument is private to each activation, including nested
// guest calls. Persistent blocks and MT use the relocation array or zero.
// Plain ST blocks have no relocations and receive the unpaid chain count.
static constexpr U32 WASM_RELOC_LOCAL     = 1;
#ifndef BOXEDWINE_MULTI_THREADED
static constexpr U32 WASM_DEFERRED_COUNT_LOCAL = 1;
#endif
// First GP register local (eax).
static constexpr U32 WASM_GP_LOCAL_BASE   = 2;
// Segment address locals (cs, ds, ss, es).
static constexpr U32 WASM_SEG_LOCAL_BASE  = 10;
// Scratch temporaries.
static constexpr U32 WASM_TMP_LOCAL_BASE  = 14;
static constexpr U32 WASM_TMP_LOCAL_COUNT = 32;
// i64 scratch local for 64-bit multiply (imulRRI/imulRR overflow tracking).
static constexpr U32 WASM_I64_SCRATCH     = 46;  // WASM_TMP_LOCAL_BASE + WASM_TMP_LOCAL_COUNT
// f64 scratch locals used by the shared JitFPU implementation.
static constexpr U32 WASM_F64_LOCAL_BASE  = 47;
static constexpr U32 WASM_F64_LOCAL_COUNT = 8;
// v128 scratch locals used by MMX/SIMD lowering.
static constexpr U32 WASM_V128_LOCAL_BASE  = WASM_F64_LOCAL_BASE + WASM_F64_LOCAL_COUNT;
static constexpr U32 WASM_V128_LOCAL_COUNT = 12;
static constexpr U32 WASM_DIRECT_LOOP_BUDGET_LOCAL = WASM_V128_LOCAL_BASE + WASM_V128_LOCAL_COUNT;
// Dedicated XMM locals must not be released by the SIMD scratch allocator.
static constexpr U32 WASM_XMM_LOCAL_BASE = WASM_DIRECT_LOOP_BUDGET_LOCAL + 1;
static constexpr U32 WASM_XMM_LOCAL_COUNT = 8;
// Persistent x87 locals are separate from the per-instruction scratch pools.
static constexpr U32 WASM_FPU_CACHE_BASE = WASM_XMM_LOCAL_BASE + WASM_XMM_LOCAL_COUNT;
static constexpr U32 WASM_FPU_TAG_BASE = WASM_FPU_CACHE_BASE + 8;
static constexpr U32 WASM_FPU_TOP_LOCAL = WASM_FPU_TAG_BASE + 8;
// Total WASM local slots, including parameters.
static constexpr U32 WASM_FPU_VALID_BASE = WASM_FPU_TOP_LOCAL + 1;
// Adjacent flag consumers may reuse this value across scratch-pool resets.
static constexpr U32 WASM_FLAG_RESULT_LOCAL = WASM_FPU_VALID_BASE + 8;
static constexpr U32 WASM_LOOP_CARRY_LOCAL = WASM_FLAG_RESULT_LOCAL + 1;
static constexpr U32 WASM_LOCAL_COUNT = WASM_LOOP_CARRY_LOCAL + 1;

// ---------------------------------------------------------------------------
// Mapping from emulated register index to WASM local index.
// emulatedReg 0-7 → WASM_GP_LOCAL_BASE + emulatedReg
// ---------------------------------------------------------------------------
static inline U32 wasmLocalForGPReg(U8 emulatedReg) {
    return WASM_GP_LOCAL_BASE + emulatedReg;
}

// ---------------------------------------------------------------------------
// JitWasmCodeGen
// ---------------------------------------------------------------------------
// Families of 32-bit lazy-flag producers whose flags the WASM JIT evaluates
// inline (see wasmLazyKindOf in jitWasmCodeGen.cpp).
enum class WasmLazyKind { Logic, Sub, Add, Dec, Inc };

class JitWasmCodeGen : public JitSSE {
public:
    explicit JitWasmCodeGen(CPU* cpu);
    ~JitWasmCodeGen() override;

    // -----------------------------------------------------------------------
    // JitCodeGen / Jit pure virtual interface
    // (all methods must be implemented to satisfy the abstract base classes)
    // -----------------------------------------------------------------------

    // --- Register management ---
    RegPtr getStringRegEcx() override;
    RegPtr getStringRegEsi() override;
    RegPtr getStringRegEdi() override;
    RegPtr getReg(U8 reg, S8 hint = -1, bool load = true) override;
    RegPtr getReg8(U8 reg, bool load = true) override;
    RegPtr getReadOnlyReg(U8 reg, bool delayed = false, S8 hint = -1) override;
    RegPtr getReadOnlyReg8(U8 reg, bool delayed = false, S8 hint = -1) override;
    RegPtr getTmpReg() override;
    RegPtr getTmpReg8() override;
    RegPtr getTmpRegWithHint(S8 hint) override;
    RegPtr getTmpRegForCallResult() override;
    RegPtr getTmpReg(U8 reg, bool delayed = false, S8 hint = -1) override;
    RegPtr getTmpReg8(U8 reg, bool delayed = false, S8 hint = -1) override;
    RegPtr getReadOnlySegAddress(U8 seg) override;
    RegPtr getTmpSegAddress(U8 seg) override;
    RegPtr getReadOnlySegValue(U8 seg) override;
    U32    getAvailableTmpRegCount() override;
    bool   isTmpRegAvailable() override;
    void   forceSyncBackIfNotCached(RegPtr reg) override;

    void dynamic_movr8e8(DecodedOp* op) override { movFromMemory(op, JitWidth::b8, JitWidth::b8); }
    void dynamic_movr16e16(DecodedOp* op) override { movFromMemory(op, JitWidth::b16, JitWidth::b16); }
    void dynamic_movr32e32(DecodedOp* op) override { movFromMemory(op, JitWidth::b32, JitWidth::b32); }
    void dynamic_movGwXzE8(DecodedOp* op) override { movFromMemory(op, JitWidth::b16, JitWidth::b8); }
    void dynamic_movGwSxE8(DecodedOp* op) override { movFromMemory(op, JitWidth::b16, JitWidth::b8, true); }
    void dynamic_movGdXzE8(DecodedOp* op) override { movFromMemory(op, JitWidth::b32, JitWidth::b8); }
    void dynamic_movGdSxE8(DecodedOp* op) override { movFromMemory(op, JitWidth::b32, JitWidth::b8, true); }
    void dynamic_movGdXzE16(DecodedOp* op) override { movFromMemory(op, JitWidth::b32, JitWidth::b16); }
    void dynamic_movGdSxE16(DecodedOp* op) override { movFromMemory(op, JitWidth::b32, JitWidth::b16, true); }

    void dynamic_addssE32(DecodedOp* op) override { scalarSseFromMemory(op, JitWidth::b32, WASM_F32_ADD); }
    void dynamic_subssE32(DecodedOp* op) override { scalarSseFromMemory(op, JitWidth::b32, WASM_F32_SUB); }
    void dynamic_mulssE32(DecodedOp* op) override { scalarSseFromMemory(op, JitWidth::b32, WASM_F32_MUL); }
    void dynamic_divssE32(DecodedOp* op) override { guardSseDiv(); scalarSseFromMemory(op, JitWidth::b32, WASM_F32_DIV); }
    void dynamic_sqrtssE32(DecodedOp* op) override { scalarSseFromMemory(op, JitWidth::b32, WASM_F32_SQRT, true); }
    void dynamic_addsdXmmE64(DecodedOp* op) override { scalarSseFromMemory(op, JitWidth::b64, WASM_F64_ADD); }
    void dynamic_subsdXmmE64(DecodedOp* op) override { scalarSseFromMemory(op, JitWidth::b64, WASM_F64_SUB); }
    void dynamic_mulsdXmmE64(DecodedOp* op) override { scalarSseFromMemory(op, JitWidth::b64, WASM_F64_MUL); }
    void dynamic_divsdXmmE64(DecodedOp* op) override { scalarSseFromMemory(op, JitWidth::b64, WASM_F64_DIV); }
    void dynamic_sqrtsdXmmE64(DecodedOp* op) override { scalarSseFromMemory(op, JitWidth::b64, WASM_F64_SQRT, true); }

    // --- EIP ---
    RegPtr readEip() override;
    void   writeEip(RegPtr eip) override;
    void   writeEip(U32 eip) override;

    // --- Jumps ---
    void jmpHost(RegPtr reg) override;
    void jmpHost(DYN_PTR_SIZE address) override;

    // --- Arithmetic ---
    void addReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void addValue(JitWidth w, RegPtr reg, U32 imm) override;
    void addValueWithDest(JitWidth w, RegPtr dst, RegPtr reg, U32 imm) override;
    void orReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void orValue(JitWidth w, RegPtr reg, U32 imm) override;
    void subReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void subValue(JitWidth w, RegPtr reg, U32 imm) override;
    void andReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void andValue(JitWidth w, RegPtr reg, U32 imm) override;
#ifdef BOXEDWINE_64
    void andValue64(RegPtr reg, U64 imm) override;
#endif
    void xorReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void xorValue(JitWidth w, RegPtr reg, U32 imm) override;
    void shrReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void shrValue(JitWidth w, RegPtr reg, U32 imm) override;
    void shlReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void shlValue(JitWidth w, RegPtr reg, U32 imm) override;
    void sarReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void sarValue(JitWidth w, RegPtr reg, U32 imm) override;
    void notReg2(JitWidth w, RegPtr reg) override;
    void negReg2(JitWidth w, RegPtr reg) override;
    void bsfReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void bsrReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void rolReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void rolValue(JitWidth w, RegPtr reg, U32 imm) override;
    void rorReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void rorValue(JitWidth w, RegPtr reg, U32 imm) override;
    void rclReg(JitWidth w, RegPtr reg, RegPtr rm, RegPtr cf) override;
    void rclValue(JitWidth w, RegPtr reg, U32 imm, RegPtr cf) override;
    void rcrReg(JitWidth w, RegPtr reg, RegPtr rm, RegPtr cf) override;
    void rcrValue(JitWidth w, RegPtr reg, U32 imm, RegPtr cf) override;
    void shrdReg(JitWidth w, RegPtr reg, RegPtr rm, RegPtr cl) override;
    void shrdValue(JitWidth w, RegPtr reg, RegPtr rm, U32 imm) override;
    void shldReg(JitWidth w, RegPtr reg, RegPtr rm, RegPtr cl) override;
    void shldValue(JitWidth w, RegPtr reg, RegPtr rm, U32 imm) override;
    void xchgReg(JitWidth w, RegPtr dest, RegPtr src) override;
    void xaddReg(JitWidth w, RegPtr reg, RegPtr rm) override;
    void mulReg(JitWidth w, RegPtr reg) override;
    void imulReg(JitWidth w, RegPtr reg) override;
    void imulRRI(JitWidth w, RegPtr dst, RegPtr src, U32 src2, RegPtr overflow = nullptr) override;
    void imulRR(JitWidth w, RegPtr dst, RegPtr src, RegPtr overflow = nullptr) override;
    void divRegRegWithRemainder(JitWidth w, RegPtr dest, RegPtr destHigh, RegPtr src) override;
    void idivRegRegWithRemainder(JitWidth w, RegPtr dest, RegPtr destHigh, RegPtr src) override;
    void byteSwapReg32(RegPtr reg) override;
    RegPtr compareReg(JitWidth w, RegPtr r1, RegPtr r2, JitEvaluate cond, RegPtr res = nullptr) override;
    RegPtr compareValue(JitWidth w, RegPtr r, U32 val, JitEvaluate cond, RegPtr res = nullptr) override;
    RegPtr testZeroReg(JitWidth w, RegPtr reg, RegPtr res = nullptr) override;
    void absReg(JitWidth w, RegPtr reg) override;
    void clzReg(JitWidth w, RegPtr result, RegPtr reg) override;

    // --- Move ---
    void mov(JitWidth w, RegPtr dest, RegPtr src) override;
    void movzx(JitWidth dw, RegPtr dest, JitWidth sw, RegPtr src) override;
    void movsx(JitWidth dw, RegPtr dest, JitWidth sw, RegPtr src) override;
    void movValue(JitWidth w, RegPtr dst, DYN_PTR_SIZE imm) override;

    // --- Flags ---
    void storeLazyFlagType(LazyFlagType flags) override;
    void storeLazyFlagsDest(RegPtr reg) override;
    void storeLazyFlagsSrc(RegPtr reg) override;
    void storeLazyFlagsSrc(U32 value) override;
    void storeLazyFlagsResult(RegPtr reg) override;
    void storeLazyFlagsOldCF(RegPtr reg) override;
    void fillFlags(U32 flags = PF | SF | AF | CF | OF | ZF) override;
    RegPtr getZF() override;
    RegPtr getCF() override;
    void orCPUFlags(RegPtr reg) override;
    void xorCPUFlagsImmV2(U32 imm) override;
    void andCPUFlagsImmV2(U32 imm) override;
    void orCPUFlagsImmV2(U32 imm) override;
    RegPtr getReadOnlyFlags(RegPtr tmp = nullptr) override;
    RegPtr getFlagsInTmp(RegPtr reg = nullptr) override;
    void setFlags(RegPtr flags, U32 mask) override;
    void writeFlags(RegPtr flags) override;
    RegPtr getCondition(JitConditional cond, RegPtr res = nullptr) override;
    RegPtr getConditionCalculationReg(U32 index = 0) override;

    // --- Control flow ---
    void If(JitWidth w, RegPtr reg) override;
    void IfTest(JitWidth w, RegPtr reg, RegPtr mask) override;
    void IfTest(JitWidth w, RegPtr reg, U32 mask) override;
    void IfNotTestBit(JitWidth w, RegPtr reg, U32 bitPos) override;
    void IfTestBit(JitWidth w, RegPtr reg, U32 bitPos) override;
    void IfEqual(JitWidth w, RegPtr reg, DYN_PTR_SIZE value) override;
    void IfEqual(JitWidth w, RegPtr r1, RegPtr r2) override;
    void IfNotEqual(JitWidth w, RegPtr reg, DYN_PTR_SIZE value) override;
    void IfNotEqual(JitWidth w, RegPtr reg, RegPtr r2) override;
    void IfLessThan(JitWidth w, ComparisonType type, RegPtr reg, U32 value) override;
    void IfLessThan(JitWidth w, ComparisonType type, RegPtr r1, RegPtr r2) override;
    void IfGreaterThanOrEqual(JitWidth w, ComparisonType type, RegPtr r1, RegPtr r2) override;
    void IfGreaterThanOrEqual(JitWidth w, ComparisonType type, RegPtr reg, U32 value) override;
    void IfGreaterThan(JitWidth w, ComparisonType type, RegPtr r1, RegPtr r2) override;
    void IfGreaterThan(JitWidth w, ComparisonType type, RegPtr reg, U32 value) override;
    void IfNot(JitWidth w, RegPtr reg) override;
    void IfNotCPU(JitWidth w, RegPtr sib, U8 lsl, U32 offset) override;
    void IfCondition(JitConditional cond) override;
    void JumpIfCondition(JitConditional cond, U32 address) override;
    U32  MarkJumpLocation() override;
    void Goto(U32 location) override;
    U32  LoopBegin() override;
    void LoopEnd() override;
    void IfDF() override;
    void IfSmallStack() override;
    void StartElse() override;
    void EndIf() override;
    void JumpInBlock(U32 address) override;
    void blockExit() override;
    void blockNext1(U32 eip, DecodedOp* op) override;
    void blockNext2(U32 eip, DecodedOp* op) override;
    void jumpEip(RegPtr reg) override;
    void onTestEnd(DecodedOp* op) override;

    // --- Memory access (JitCodeGen pure virtuals) ---
    void readMMU(RegPtr dest, RegPtr index, U32 offset = 0) override;
    void readMMU(RegPtr dest, U32 index) override;
    RegPtr readCPU(JitWidth w, U32 offset, RegPtr res = nullptr) override;
    RegPtr readCPU(JitWidth w, RegPtr sib, U8 lsl, U32 offset, RegPtr res = nullptr) override;
    void writeCPU(JitWidth w, RegPtr sib, U8 lsl, U32 offset, RegPtr src) override;
    void writeCPU(JitWidth w, U32 offset, RegPtr src) override;
    void writeCPUValue(JitWidth w, RegPtr sib, U8 lsl, U32 offset, DYN_PTR_SIZE src) override;
    void writeCPUValue(JitWidth w, U32 offset, DYN_PTR_SIZE src) override;
    void readHost(JitWidth w, MemPtr address, RegPtr result, bool emulatedMemory = true) override;
    void writeHost(JitWidth w, MemPtr address, RegPtr src, bool emulatedMemory = true) override;
    void writeHost(JitWidth w, MemPtr address, U32 imm, bool emulatedMemory = true) override;
    void clearMMUPermissionIfSpansPage(JitWidth w, RegPtr offset, RegPtr reg) override;
    void clearIfSpansPage(JitWidth w, RegPtr offset, RegPtr reg) override;

    // --- Emulated memory read/write (with MMU) ---
    RegPtr readWriteMem(JitWidth w, RegPtr addressReg,
                        std::function<void(RegPtr)> prepareWrite,
                        S8 hint = -1, bool forceMmuCheck = false) override;
    RegPtr read(JitWidth w, RegPtr addressReg,
                std::function<void(MemPtr)> customOp = nullptr,
                std::function<void()> failedOp = nullptr,
                RegPtr tmp = nullptr, bool checkAlignment = true) override;
    void write(JitWidth w, RegPtr addressReg, RegPtr src,
               std::function<void(MemPtr)> customOp = nullptr,
               std::function<void()> failedOp = nullptr,
               bool checkAlignment = true) override;
    void writeWithMmuCheck(JitWidth w, RegPtr addressReg, RegPtr src, std::function<void(MemPtr)> customOp = nullptr, std::function<void()> failedOp = nullptr, bool checkAlignment = true) override;
    RegPtr read(JitWidth w, MemPtr address, RegPtr result = nullptr) override;
    void   write(JitWidth w, MemPtr address, RegPtr src) override;
    void   write(JitWidth w, MemPtr address, U32 imm) override;

    // --- Function calls ---
    void callHostFunction(void* address, const std::vector<DynParam>& params,
                          bool restoreCache = true, bool saveCache = true) override;
    void withCpuRegisterState(U32 readRegs, U32 writtenRegs, const std::function<void()>& body) override;
    void callNonFaultingCpuHelper(void (*helper)(CPU*, U32), U32 arg, U32 readRegs, U32 writtenRegs) override;
    void callHostFunctionWithResult(RegPtr result, void* address,
                                    const std::vector<DynParam>& params) override;
    void emulateSingleOp() override;
    void dynamic_wait(DecodedOp* op) override;
    void dynamic_pause(DecodedOp* op) override;
    void dynamic_loop(DecodedOp* op) override;
    void dynamic_loopz(DecodedOp* op) override;
    void dynamic_loopnz(DecodedOp* op) override;
    void hintLikelyStringLoopContinue() override;
    void dynamic_FILD_QWORD_INTEGER(DecodedOp* op) override;
    void dynamic_fxsave(DecodedOp* op) override;
    void dynamic_int99(DecodedOp* op) override;
    void dynamic_fxrstor(DecodedOp* op) override;
    void nakedCall(RegPtr reg) override;
    void nakedReturn() override;

    // --- Direct operations ---
    void direct_cmp(JitWidth w, RegPtr left, RegPtr right) override;
    void direct_cmp(JitWidth w, RegPtr left, U32 right) override;
    void direct_test(JitWidth w, RegPtr left, RegPtr right) override;
    void direct_test(JitWidth w, RegPtr left, U32 right) override;
    void direct_flags_op(JitWidth w, JitFlagOp op, RegPtr dst, RegPtr src) override;
    void direct_flags_op(JitWidth w, JitFlagOp op, RegPtr dst, U32 src) override;
    void direct_flags_op_with_cf(JitWidth w, JitCarryOp op, RegPtr dst, RegPtr src, RegPtr cf) override;
    void direct_flags_op_with_cf(JitWidth w, JitCarryOp op, RegPtr dst, U32 src, RegPtr cf) override;
    void direct_neg(JitWidth w, RegPtr dst) override;
    void direct_jump(JitConditional cond, U32 address) override;
    void direct_cmov(JitWidth w, JitConditional cond, RegPtr dst, RegPtr src) override;
    void direct_setcc(JitConditional cond, RegPtr dst) override;
    bool directDoesAffectFlags(DecodedOp* op) override;

    // --- JitFPU backend hooks ---
    bool supportsFpuStackCache() const override { return true; }
    bool supportsFpuLoopCache() const override { return true; }
    void materializeFpuCache(U8 slotMask = 0xff) override;
    RegPtr getFpuCacheValidReg(U8 index) override;
    FPURegPtr getFpuCacheReg(U8 index) override;
    RegPtr getFpuCacheTagReg(U8 index) override;
    RegPtr getFpuCacheTopReg() override;
    void moveFpuReg(FPURegPtr dst, FPURegPtr src) override;
    bool loadFpuValue(FPURegPtr dst, RegPtr index, RegPtr valid, bool nearest = true) override;
    void fpuMath(FpuMath op, FPURegPtr dst, FPURegPtr src) override;
    void fpuAtan2(FPURegPtr dst, FPURegPtr y, FPURegPtr x) override;
    RegPtr classifyFpu(FPURegPtr value) override;
    RegPtr classifyExtendedFpu(RegPtr index) override;
    void fpuSlotArithmetic(U8 operation, RegPtr st0, RegPtr st1) override;
    void fpuRemainder(FPURegPtr x, FPURegPtr y, RegPtr xValid, RegPtr yValid, RegPtr st0, RegPtr st1, bool nearest, const std::function<void()>& slow) override;
    void fpuScale(FPURegPtr x, FPURegPtr y, RegPtr xValid, RegPtr yValid, RegPtr st0, RegPtr st1) override;
    void fpuExtract(FPURegPtr x, RegPtr valid, RegPtr st0, RegPtr result) override;
    void accessFpu80(RegPtr address, bool store, const std::function<void(MemPtr)>& action) override;
    void accessFpuEnvironment(RegPtr address, U32 size, bool store, const std::function<void(MemPtr)>& action) override;
    void withFpuScratchScope(const std::function<void()>& action) override;
    void transferFpu80(MemPtr address, RegPtr index, bool store, bool bcd) override;
    void saveFpu80(MemPtr address, RegPtr index, FPURegPtr value, RegPtr valid) override;
    void storeFpuBcd(MemPtr address, RegPtr index, FPURegPtr value, RegPtr valid) override;
    void loadInt64ToExtended(MemPtr address, RegPtr index) override;
    void storeExtendedAsInt64(RegPtr index, MemPtr address, bool truncate) override;
    FPURegPtr getFPUTmp() override;
    void storeCpuFpuReg(FPURegPtr reg, RegPtr index) override;
    void loadCpuFpuReg(FPURegPtr reg, RegPtr index) override;
    void loadCpuFpuRegConst(FPURegPtr reg, U32 offset) override;
    void cacheFpuReg(U32 regIndex) override;
    void storeFpuReg(FPURegPtr reg, MemPtr address, DynFpuWidth width = DYN_FPU_64_BIT) override;
    void loadFpuReg(FPURegPtr reg, MemPtr address, DynFpuWidth width = DYN_FPU_64_BIT) override;
    void loadFpuRegFromInt(FPURegPtr reg, MemPtr address) override;
    void fpuRegExtend32To64(FPURegPtr dst, FPURegPtr src) override;
    void fpuReg64To32(FPURegPtr dst, FPURegPtr src) override;
    RegPtr fpuRegToInt32(FPURegPtr fpuRegSrc, bool truncate) override;
    void regToFpuReg(FPURegPtr dst, RegPtr src) override;
#ifdef BOXEDWINE_64
    void regToFpuReg64(FPURegPtr dst, RegPtr src) override;
#endif
    bool useFpuRounding = false;
    void updateFPURounding() override;
    void restoreFPURounding() override;
    void roundFPUToInt64(FPURegPtr src) override;
    void storeFPUToInt64(FPURegPtr src, MemPtr address, bool truncate) override;
    void fpuAdd(FPURegPtr dst, FPURegPtr src) override;
    void fpuMul(FPURegPtr dst, FPURegPtr src) override;
    void fpuSub(FPURegPtr dst, FPURegPtr src) override;
    void fpuDiv(FPURegPtr dst, FPURegPtr src) override;
    void fpuXor(FPURegPtr dst, FPURegPtr src) override;
    void fpuAnd(FPURegPtr dst, FPURegPtr src) override;
    void fpuAbs(FPURegPtr dst) override;
    void fpuSqrt(FPURegPtr dst, FPURegPtr src) override;
    void doFCOM(FPURegPtr fpuReg1, FPURegPtr fpuReg2, RegPtr ordTags) override;
    void doFCOMI(FPURegPtr fpuReg1, FPURegPtr fpuReg2, RegPtr ordTags) override;
    void fcompare(FPURegPtr fpuReg1, FPURegPtr fpuReg2, RegPtr ordTags,
                  const std::function<void()>& pfnEqual,
                  const std::function<void()>& pfnLessThan,
                  const std::function<void()>& pfnGreaterThan,
                  const std::function<void()>& pfnInvalid) override;
    RegPtr fcompareResult(FPURegPtr fpuReg1, FPURegPtr fpuReg2, RegPtr ordTags);
    void emitSelectI32ByFCompareResult(RegPtr compare, U32 greater, U32 less, U32 equal, U32 invalid);

    // WASM-specific fallbacks for cases where the shared JIT implementation
    // has side effects that do not match the WASM backend.
    void dynamic_popSeg16(DecodedOp* op) override {
        cpu->thread->process->hasSetSeg[op->reg] = true;
        emulateSingleOp();
    }
    void dynamic_popSeg32(DecodedOp* op) override {
        cpu->thread->process->hasSetSeg[op->reg] = true;
        emulateSingleOp();
    }

    // Shift/rotate family: narrow rol/ror inline when CF/OF are not needed;
    // the shared dynamic ops still fall back for those flag-producing cases.
    void dynamic_rcl8_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl8_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl8cl_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl8cl_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl16_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl16_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl16cl_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl16cl_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl32_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl32_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl32cl_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcl32cl_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr8_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr8_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr8cl_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr8cl_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr16_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr16_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr16cl_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr16cl_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr32_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr32_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr32cl_reg_op(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_rcr32cl_mem_op(DecodedOp* op) override { emulateSingleOp(); }
    // shl/shr/sar (all widths, imm + cl) — base-class codegen emits
    // native i32.shl/shr_u/shr_s with lazy-flag plumbing. WASM's shifts
    // implicitly mask count to 5 bits (matches x86 b32); b8/b16 forms
    // rely on emitBinOp's post-op maskToWidth, and sar additionally
    // sign-extends to 32 before i32.shr_s.
    // Narrow one-operand IMUL/PopA: narrow IMUL's result is correct, but
    // its shared CF/OF path uses signed width-sensitive branches that the
    // WASM backend does not sign-extend yet. Route those and PopA through
    // the normal CPU.
    void dynamic_imulR8(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_imulE8(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_imulR16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_imulE16(DecodedOp* op) override { emulateSingleOp(); }
    // 32-bit two/three-operand IMUL uses the shared dynamic ops plus the WASM
    // imulRR/imulRRI helpers below; 16-bit forms still fall back until their
    // flag path is fixed.
    void dynamic_dimulcr16r16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_dimulcr16e16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_dimulr16r16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_dimulr16e16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_popA16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_popA32(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_pushA16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_pushA32(DecodedOp* op) override { emulateSingleOp(); }

    // DIV/IDIV/RCL/RCR: the JIT helpers
    // (`divRegRegWithRemainder`, `rclReg`, `absReg`, ...)
    // are stubbed as `emulateSingleOp` here, which only works at the *op*
    // level. Inline use of those helpers — e.g. `Jit::div8` calls absReg+
    // absReg+callback within one op — would dispatch the entire instruction
    // multiple times via runNextSingleOp, corrupting state. Bypass the
    // helper-based codegen by overriding the whole op to emulateSingleOp.
    void dynamic_divR8(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_divE8(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_idivR8(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_idivE8(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_divR16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_divE16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_idivR16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_idivE16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_divR32(DecodedOp* op) override;
    void dynamic_divE32(DecodedOp* op) override;
    void dynamic_idivR32(DecodedOp* op) override;
    void dynamic_idivE32(DecodedOp* op) override;
    // (RCL/RCR/SHLD/SHRD ops already overridden in the shift/rotate block above.)

    // Narrow memory XADD / narrow memory CMPXCHG: lazy-flag and
    // read/modify/write plumbing doesn't round-trip cleanly to WASM for
    // these yet. 32-bit non-lock XADD, register XADD, and register CMPXCHG
    // are handled by WASM-capable dynamic handlers.
    void dynamic_xaddr8r8(DecodedOp* op) override { dynamic_RR_WriteBoth(op, JitWidth::b8, &Jit::xaddReg, FLAGS_ADD8); }
    void dynamic_xaddr8e8(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_xaddr16r16(DecodedOp* op) override { dynamic_RR_WriteBoth(op, JitWidth::b16, &Jit::xaddReg, FLAGS_ADD16); }
    void dynamic_xaddr16e16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_xaddr32r32(DecodedOp* op) override { dynamic_RR_WriteBoth(op, JitWidth::b32, &Jit::xaddReg, FLAGS_ADD32); }
    void dynamic_xaddr32e32(DecodedOp* op) override { dynamic_RM_WriteM(op, JitWidth::b32, &Jit::xaddReg, FLAGS_ADD32); }
    void dynamic_cmpxchgr8r8(DecodedOp* op) override;
    void dynamic_cmpxchge8r8(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_cmpxchgr16r16(DecodedOp* op) override;
    void dynamic_cmpxchge16r16(DecodedOp* op) override { emulateSingleOp(); }
    void dynamic_cmpxchgr32r32(DecodedOp* op) override;
    void dynamic_cmpxchge32r32(DecodedOp* op) override;
#ifdef BOXEDWINE_MULTI_THREADED
    void dynamic_xchge32r32_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Xchg, 0, FLAGS_NONE, false, true); }
    void dynamic_xaddr32e32_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Add, WASM_I32_ADD, FLAGS_ADD32, false, true); }
    void dynamic_adde32r32_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Add, WASM_I32_ADD, FLAGS_ADD32, false, false); }
    void dynamic_add32_mem_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Add, WASM_I32_ADD, FLAGS_ADD32, true, false); }
    void dynamic_sube32r32_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Sub, WASM_I32_SUB, FLAGS_SUB32, false, false); }
    void dynamic_sub32_mem_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Sub, WASM_I32_SUB, FLAGS_SUB32, true, false); }
    void dynamic_ande32r32_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::And, WASM_I32_AND, FLAGS_AND32, false, false); }
    void dynamic_and32_mem_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::And, WASM_I32_AND, FLAGS_AND32, true, false); }
    void dynamic_ore32r32_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Or, WASM_I32_OR, FLAGS_OR32, false, false); }
    void dynamic_or32_mem_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Or, WASM_I32_OR, FLAGS_OR32, true, false); }
    void dynamic_xore32r32_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Xor, WASM_I32_XOR, FLAGS_XOR32, false, false); }
    void dynamic_xor32_mem_lock(DecodedOp* op) override { lockedRmw32(op, WasmAtomicRmw::Xor, WASM_I32_XOR, FLAGS_XOR32, true, false); }
    void dynamic_cmpxchge32r32_lock(DecodedOp* op) override;
    void dynamic_cmpxchg8b_lock(DecodedOp* op) override;
    void dynamic_inc32_mem32_lock(DecodedOp* op) override { lockedIncDec32(op, true); }
    void dynamic_dec32_mem32_lock(DecodedOp* op) override { lockedIncDec32(op, false); }
#endif
    void dynamic_cmpxchgg8b(DecodedOp* op) override { emulateSingleOp(); }

    // String ops (movs/cmps/stos/lods/scas, all widths) now use the
    // base-class native codegen; the rep'd loops route through
    // LoopBegin/LoopEnd which emit a structural WASM `loop`/`end` pair.

    void withRamPage(RegPtr address, bool store, const std::function<void(RegPtr)>& action,
        const std::function<void()>& failed) override;

    // --- SSE hook surface ---
    SSERegPtr getTmpSSE() override;
    bool isSseRegCached(U8 reg) override;
    void storeCpuXMMReg(SSERegPtr reg, U32 index) override;
    SSERegPtr loadCpuXMMReg(U8 index) override;
    SSERegPtr loadXMMFromMem128(U8 index, MemPtr address, SSERegPtr result = nullptr) override;
    SSERegPtr loadXMMFromMem32(U8 index, MemPtr address) override;
    SSERegPtr loadXMMFromMem64(U8 index, MemPtr address) override;
    SSERegPtr loadLowXMMFromMem64(U8 index, MemPtr address) override;
    SSERegPtr loadHighXMMFromMem64(U8 index, MemPtr address) override;
    void storeXMMToMem128(SSERegPtr reg, MemPtr address) override;
    void storeXMMToMem64(SSERegPtr reg, MemPtr address) override;
    void storeXMMToMem32(SSERegPtr reg, MemPtr address) override;
    void storeHighXMMToMem64(SSERegPtr reg, MemPtr address) override;
    void addpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void addssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void subpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void subssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void mulpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void mulssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void divpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void divssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void rcppsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void rcpssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void sqrtpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void sqrtssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void rsqrtpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void rsqrtssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void maxpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void maxssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void minpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void minssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void andnpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void andpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void orpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void xorpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvtpi2psXmmMmx(SSERegPtr dst, MMXRegPtr src) override;
    void cvtps2piMmxXmm(MMXRegPtr dst, SSERegPtr src) override;
    void cvtsi2ssXmmR32(SSERegPtr dst, RegPtr src) override;
    void cvtss2siR32Xmm(RegPtr dst, SSERegPtr src) override;
    void cvttps2piMmxXmm(MMXRegPtr dst, SSERegPtr src) override;
    void cvttss2siR32Xmm(RegPtr dst, SSERegPtr src) override;
    void movhlpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void movlhpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void movmskpsR32Xmm(RegPtr dst, SSERegPtr src) override;
    void movssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void shufpsXmmXmm(SSERegPtr dst, SSERegPtr src, U32 imm) override;
    void unpckhpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void unpcklpsXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cmppsXmmXmm(SSERegPtr dst, SSERegPtr src, U32 imm) override;
    void cmpssXmmXmm(SSERegPtr dst, SSERegPtr src, U32 imm) override;
    void comissXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void ucomissXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void sfence() override;
    void stmxcsr(MemPtr address) override;
    void ldmxcsr(MemPtr address) override;
#ifdef BOXEDWINE_64
    void cvtsi2sdXmmR64(SSERegPtr dst, RegPtr src) override;
#endif
    void addpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void addsdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void subpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void subsdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void mulpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void mulsdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void divpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void divsdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void maxpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void maxsdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void minpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void minsdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void paddbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void paddwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void padddXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void paddqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void paddsbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void paddswXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void paddusbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void padduswXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psubbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psubwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psubdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psubqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psubsbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psubswXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psubusbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psubuswXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pmaddwdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pmulhwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pmullwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pmuludqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void sqrtpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void sqrtsdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void andnpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void andpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pandXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pandnXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void porXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pslldqXmm(SSERegPtr dst, U32 imm) override;
    void psllqXmm(SSERegPtr dst, U32 imm) override;
    void pslldXmm(SSERegPtr dst, U32 imm) override;
    void psllwXmm(SSERegPtr dst, U32 imm) override;
    void psradXmm(SSERegPtr dst, U32 imm) override;
    void psrawXmm(SSERegPtr dst, U32 imm) override;
    void psrldqXmm(SSERegPtr dst, U32 imm) override;
    void psrlqXmm(SSERegPtr dst, U32 imm) override;
    void psrldXmm(SSERegPtr dst, U32 imm) override;
    void psrlwXmm(SSERegPtr dst, U32 imm) override;
    void psllqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pslldXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psllwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psradXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psrawXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psrlqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psrldXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psrlwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pxorXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void orpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void xorpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cmppdXmmXmm(SSERegPtr dst, SSERegPtr src, U32 imm) override;
    void cmpsdXmmXmm(SSERegPtr dst, SSERegPtr src, U32 imm) override;
    void comisdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void ucomisdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pcmpgtbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pcmpgtwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pcmpgtdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pcmpeqbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pcmpeqwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pcmpeqdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvtdq2pdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvtdq2psXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvtpd2piMmxXmm(MMXRegPtr dst, SSERegPtr src) override;
    void cvtpi2pdXmmMmx(SSERegPtr dst, MMXRegPtr src) override;
    void cvtpd2dqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvtpd2psXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvttpd2piMmxXmm(MMXRegPtr dst, SSERegPtr src) override;
    void cvtps2dqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvtps2pdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvtsd2siR32Xmm(RegPtr dst, SSERegPtr src) override;
    void cvtsd2ssXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvtsi2sdXmmR32(SSERegPtr dst, RegPtr src) override;
    void cvtss2sdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvttpd2dqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvttps2dqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void cvttsd2siR32Xmm(RegPtr dst, SSERegPtr src) override;
    void movsdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void movupdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void movmskpd(RegPtr dst, SSERegPtr src) override;
    void movd(RegPtr dst, SSERegPtr src) override;
    void movd(SSERegPtr dst, RegPtr src) override;
    void movdq2q(MMXRegPtr dst, SSERegPtr src) override;
    void movq2dq(SSERegPtr dst, MMXRegPtr src) override;
    void movq(SSERegPtr dst, SSERegPtr src) override;
    void maskmovdqu(SSERegPtr dst, SSERegPtr src, MemPtr address) override;
    void pshufdXmmXmm(SSERegPtr dst, SSERegPtr src, U32 imm) override;
    void pshufhwXmmXmm(SSERegPtr dst, SSERegPtr src, U32 imm) override;
    void pshuflwXmmXmm(SSERegPtr dst, SSERegPtr src, U32 imm) override;
    void shufpdXmmXmm(SSERegPtr dst, SSERegPtr src, U32 imm) override;
    void unpckhpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void unpcklpdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void punpckhbwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void punpckhwdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void punpckhdqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void punpckhqdqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void punpcklbwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void punpcklwdXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void punpckldqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void punpcklqdqXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void packssdwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void packsswbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void packuswbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pavgbXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pavgwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void psadbwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pmaxswXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pmaxubXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pminswXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pminubXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void pmulhuwXmmXmm(SSERegPtr dst, SSERegPtr src) override;
    void lfence() override;
    void mfence() override;
    void clflush(MemPtr address) override;
    void pause() override;
    void pextrwR32Xmm(RegPtr dst, SSERegPtr src, U32 imm) override;
    void pinsrwXmmR32(SSERegPtr dst, RegPtr src, U32 imm) override;
    void pmovmskbR32Xmm(RegPtr dst, SSERegPtr src) override;
    void IfSseLessThan(SSERegPtr src1, SSERegPtr src2) override;

    // --- MMX hook surface ---
    MMXRegPtr getTmpMMX() override;
    MMXRegPtr loadMMXFromReg(RegPtr reg) override;
    void storeCpuMMXReg(MMXRegPtr reg, U32 index) override;
    void storeMMXToReg(MMXRegPtr mmx, RegPtr reg) override;
    MMXRegPtr loadCpuMMXReg(U8 index) override;
    MMXRegPtr loadMMXFromMem32(U8 index, MemPtr address) override;
    MMXRegPtr loadMMXFromMem64(U8 index, MemPtr address) override;
    void storeMMXToMem32(MMXRegPtr reg, MemPtr address) override;
    void storeMMXToMem64(MMXRegPtr reg, MemPtr address) override;
    void xorMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void orMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void andMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void andnMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psllwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psrlwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psrawMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psllwMmx(MMXRegPtr dst, U32 imm) override;
    void psrlwMmx(MMXRegPtr dst, U32 imm) override;
    void psrawMmx(MMXRegPtr dst, U32 imm) override;
    void pslldMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psrldMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psradMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pslldMmx(MMXRegPtr dst, U32 imm) override;
    void psrldMmx(MMXRegPtr dst, U32 imm) override;
    void psradMmx(MMXRegPtr dst, U32 imm) override;
    void psllqMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psrlqMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psllqMmx(MMXRegPtr dst, U32 imm) override;
    void psrlqMmx(MMXRegPtr dst, U32 imm) override;
    void paddbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void paddwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void padddMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void paddsbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void paddswMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void paddusbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void padduswMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psubbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psubwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psubdMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psubsbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psubswMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psubusbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psubuswMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pmulhwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pmullwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pmaddwdMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pcmpeqbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pcmpeqwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pcmpeqdMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pcmpgtbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pcmpgtwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pcmpgtdMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void packsswbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void packssdwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void packuswbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void punpckhbwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void punpckhwdMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void punpckhdqMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void punpcklbwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void punpcklwdMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void punpckldqMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pavgbMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pavgwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psadbwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pextrwRegMmx(RegPtr dst, MMXRegPtr src, U8 srcIndex) override;
    void pinsrwMmxReg(MMXRegPtr dest, RegPtr src, U8 dstIndex) override;
    void pmaxswMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pmaxubMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pminswMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pminubMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pmovmskbMmxMmx(RegPtr dst, MMXRegPtr src) override;
    void pmulhuwMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pshufwMmxMmx(MMXRegPtr dst, MMXRegPtr src, U8 mask) override;
    void maskmovq(MMXRegPtr src, MMXRegPtr mask, MemPtr destAddress) override;
    void paddqMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void psubqMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;
    void pmuludqMmxMmx(MMXRegPtr dst, MMXRegPtr src) override;

    // --- Code management ---
    U32  getBufferSize() override;
    U32  markBufferLocation() override;
    U32  getBufferLocation(U32 id) override;
    void copyBuffer(U8* dst, U32 size) override;
    U32  getIfJumpSize() override;
    U8*  createSyncToHost() override;
    U8*  createSyncFromHost() override;
    U8*  createBlockExit() override;
    U8*  createStartJITCode() override;
    // Returns a non-null stub so doJIT's calculateCF[0] null-check passes.
    // The stub is never actually called from WASM (nakedCall is a no-op).
    U8*  createDynamicExecutableMemory(U32* pSize = nullptr) override;
    void createHelpers() override;

    // --- Compilation lifecycle ---
    void preCompile(DecodedOp* op, bool skippedOp = false) override;
    void compile(DecodedOp* op) override;
    bool compileScalarSseRegion(DecodedOp* op);
    void emitSseDivSlowPath() override;
    void postCompile(DecodedOp* op) override;
    bool shouldStopBlockBefore(U32 eip, DecodedOp* op) override;
    bool supportsConditionalSideExit(U32, U32) const override { return true; }

    // Per-block exit metadata recorded while compiling, exported with the
    // saved module as boxedwine-jit-manifest.json so the offline cache
    // pipeline can build the successor graph for grouping and direct-call
    // rewriting. Targets are CS-relative; only the first target of each exit
    // kind is kept (enough to resolve the dominant edge).
    U32 m_manifestNext1Target = 0;
    U32 m_manifestNext2Target = 0;
    U32 m_manifestJumpTarget = 0;
    U32 m_manifestNext1Count = 0;
    U32 m_manifestNext2Count = 0;
    U32 m_manifestJumpCount = 0;
    struct ForwardTarget {
        U32 eip;
        U32 token;
    };
#ifndef BOXEDWINE_MULTI_THREADED
    struct LoopMemoryAccess {
        DecodedOp* op;
        U32 local;
        U32 firstOffset; // updates to the address registers before this access
        S32 distance;    // from first to last possible byte address (before width)
        U8 byteIndex;    // register in [0,255] at this access, or 8 for none
        U32 width;
        bool store;
        bool invariantLoad() const { return !store && !distance; }
        bool cachePerAccess() const {
            return BOXEDWINE_WASM_LOOP_MEMORY & (byteIndex != 8 ? 4 : distance ? 2 : 1);
        }
        // Offsets in the fallback body. Retain the load/store itself but
        // replace its address translation and helper paths in the RAM loop.
        U32 begin = 0, dataBegin = 0, dataEnd = 0, end = 0;
        U32 addressLocal = 0;
        U32 loadEnd = 0;   // after the load, before its local.set
        U32 storeStart = 0; // first translated address for the alias check
    };
    struct LoopCount {
        DecodedOp* compare = nullptr;
        U8 index = 8, limitReg = 8;
        U32 limitLocal = 0; // invariant memory operand, or zero
        bool down = false, signedOrder = false, untilEqual = false;
        U32 compareOffset = 0;
        U8 dirty = 0; // GP locals to publish on a non-carrying backedge
    };
#endif
    struct DirectLoop {
        U32 targetEip = 0;
        U32 sourceEip = 0;
        U32 opCount = 0;
        bool touchesFpu = false;
        bool keepsFpu = false;
        bool dynamicFpuValidity = false;
        U8 fixedFpuSlots = 0;
        bool fixedFpuLazyInputs = false;
        bool keepsRegisters = true;
        bool keepsCarry = false;
        LoopRegisterUsage registers;
        std::vector<ForwardTarget> forwardTargets;
#ifndef BOXEDWINE_MULTI_THREADED
        std::vector<LoopMemoryAccess> memory;
        bool batchAccounting = false;
        bool versioned = false;
        bool hoist = false;
        LoopCount count;
        bool directRam() const { return versioned && !memory.empty() && (BOXEDWINE_WASM_LOOP_MEMORY & 32); }
        U32 adaptiveLimit = 0;
        U32 bodyStart = 0;
#endif
    };
    // Labels surrounding the function's selected loops, for forward edges
    // that stay outside them or leave/skip a loop.
    std::vector<ForwardTarget> m_forwardTargets;
    std::vector<DirectLoop> m_directLoops;
    DirectLoop* m_directLoop = nullptr;
    U32 m_directLoopToken = 0;
    bool m_directLoopOpen = false;
    FpuStackCache m_directLoopFpuEntry;
    LoopRegisterUsage m_forwardRegionRegisters;
    bool m_keepsForwardRegisters = false;
    // Profile-guided split bookkeeping: set when shouldStopBlockBefore ends a
    // block early because a grouped-manifest split hint named an interior
    // target; cleared once the prefix block commits.
    DecodedOp* m_profileSplitTargetOp = nullptr;
    U32 m_profileSplitBlockStartEip = 0;
    U32 m_profileSplitTargetEip = 0;

    // virtual commitJIT is inherited from JitCodeGen and calls createStartJITCode
    void commitJIT(DecodedOp* op) override;

protected:
    void convertExtendedFpu(FPURegPtr dst, RegPtr index, bool nearest = true);
    void emitFpuNormalOrZero(FPURegPtr value);
    void fpuRemainderExact(RegPtr st0, RegPtr st1, bool nearest, const std::function<void()>& slow);
    void fpuRemainderNonzero(RegPtr st0, RegPtr st1, bool nearest, const std::function<void()>& slow);
    void fpuRemainderDyadic(RegPtr st0, RegPtr st1, bool nearest, const std::function<void()>& slow);
    void storeFpuRemainder(U32 xAddress, U32 xSignExp, U32 ySignExp, U32 resultSign, U32 quotient, U32 difference);
    void storeNormalDoubleAsExtended(FPURegPtr value, RegPtr index);
    void storeDoubleAsExtended(FPURegPtr value, RegPtr index) override;
    void storeInt64AsExtended(RegPtr index);
    void emitExtendedToInt64(RegPtr index, bool truncate);
    void emitFpuSlotAddress(RegPtr index);

    // Helpers used internally during code generation
    void movFromMemory(DecodedOp* op, JitWidth dstWidth, JitWidth srcWidth, bool signExtend = false);
    RegPtr readMemoryValue(JitWidth width, RegPtr address, RegPtr result, bool signExtend = false, bool allowGroup = true);
    void prepareReadGroupAddress(RegPtr address);
    ReadGroup m_readGroup;
    bool m_readGroupActive = false;
    bool m_readGroupReady = false;
    // Reserve one existing scratch local only while a group is being emitted.
    static constexpr U32 READ_GROUP_LOCAL = WASM_TMP_LOCAL_BASE + WASM_TMP_LOCAL_COUNT - 1;
#ifndef BOXEDWINE_MULTI_THREADED
    static constexpr U32 MAX_LOOP_MEMORY_SITES = 4;
    static constexpr U32 LOOP_ACCOUNTED_BUDGET = READ_GROUP_LOCAL - MAX_LOOP_MEMORY_SITES - 1;
    bool accumulateNarrowLoopRegisters(DecodedOp* op, LoopRegisterUsage& usage) const;
    void publishLoopInstructions();
    void findLoopMemory(DirectLoop& loop);
    void findLoopCount(DirectLoop& loop, size_t last, U32 unknown, const U32* delta);
    void emitLoopCount();
    void emitCountedBackedge();
    void clampLoopBudget();
    void limitLoopToSlice();
    void prepareLoopMemory();
    void checkLoopStoreOverlap();
    LoopMemoryAccess* beginLoopMemoryAccess(JitWidth width, bool store, const RegPtr& addr);
    void emitLoopMemoryVersion();
#endif
    void accessMemoryCustom(U32 widthBytes, RegPtr addressReg, bool store,
        const std::function<void(MemPtr)>& customOp, const std::function<void()>& failedOp);
    void scalarSseFromMemory(DecodedOp* op, JitWidth width, U8 instruction, bool unary = false);
    void dynamic_div32(DecodedOp* op, RegPtr src);
    void dynamic_idiv32(DecodedOp* op, RegPtr src);
    void dynamic_cmpxchgReg(JitWidth w, U8 dstReg, U8 srcReg);
    void dynamic_cmpxchgMem32(DecodedOp* op);
    void pushLazyCPUField(U32 offset);
    void pushLazyCF(WasmLazyKind kind);
    void pushLazyOF(WasmLazyKind kind);
    void pushLazyCondition(JitConditional cond, WasmLazyKind kind);
    void emitRuntimeLazyDispatch(U32 destLocal, JitConditional cond);
    // Run the current op in the interpreter and leave the block, from inside
    // a conditional arm, keeping the compiler's state for the other arm.
    void emulateSingleOpAndExitBlock();
#ifdef BOXEDWINE_MULTI_THREADED
    // Lock-prefixed ops on an aligned operand in a directly writable page
    // become one WASM atomic. Everything else (unaligned, page crossing,
    // code or unmapped pages, faults) runs in the interpreter, which uses
    // atomic_ref for aligned operands, so the two stay mutually atomic.
    U32 lockedOperandHostAddress(DecodedOp* op, U32 bytes);
    void lockedRmw32(DecodedOp* op, WasmAtomicRmw atomic, U8 combine, LazyFlagType flags, bool immediate, bool oldToReg);
    void lockedIncDec32(DecodedOp* op, bool inc);
    void emitLockStatsCount(DecodedOp* op, U32 path);
#endif
    void loadGPReg(U8 emulatedReg);   // emit: local.get cpu; i32.load; local.set localN
    void storeGPReg(U8 emulatedReg);  // emit: local.get cpu; local.get localN; i32.store
    bool keepsLoopRegisters() const {
        return m_directLoopOpen && m_directLoop->keepsRegisters;
    }
    const LoopRegisterUsage* keptRegisterUsage() const {
        if (m_keepsForwardRegisters) return &m_forwardRegionRegisters;
        return keepsLoopRegisters() ? &m_directLoop->registers : nullptr;
    }
    bool keepsForwardMemoryRegisters() const {
        return m_keepsForwardRegisters && m_forwardRegionRegisters.touchesMemory;
    }
    void syncForwardMemoryJoin();
    void prepareForwardRegisterRegion();
    void findDirectLoopCandidates();
    void findForwardTargets();
    bool emitDirectLoopBackedge(U32 address);
    bool emitForwardBranch(U32 address);

    // Emit cpu_ptr onto WASM stack (local.get 0)
    void pushCpuPtr();

    // Emit load of a register value onto the WASM stack (does NOT set a local).
    // Honors JitReg::isHigh (shifts right 8) so the value at stack top
    // represents the register *as referenced* (e.g. AH value).
    void pushRegValue(RegPtr reg);
    // Emit store from WASM stack top to register's local.
    // For GP registers at 8/16-bit width, merges with the existing local so
    // that unreferenced upper bits (or other half of a byte pair) are preserved.
    void popToReg(JitWidth w, RegPtr reg);
    // Back-compat: default to 32-bit writes.
    void popToReg(RegPtr reg) { popToReg(JitWidth::b32, reg); }

    // Mask a value to the given width and leave on WASM stack
    void maskToWidth(JitWidth w);

    // Helper: emit an i32 binary operation between two registers
    void emitBinOp(JitWidth w, RegPtr dst, RegPtr src, U8 wasmOp32, U8 wasmOp64 = 0);
    void emitBinOpImm(JitWidth w, RegPtr dst, U32 imm, U8 wasmOp32);
    void emitNarrowRotate(JitWidth w, RegPtr reg, RegPtr count, U32 imm, bool countIsImm, bool left);

    // Emit a C++ helper call via function table index
    // The helper has signature: void helper(CPU* cpu)
    void callCppHelper(void* helperFn);

    // Give up on this block: commitJIT runs its ops in the interpreter instead
    // of publishing the module. Used where emitting valid code is impossible.
    void abandonBlock(const char* reason);

    // Allocate a scratch local (from WASM_TMP_LOCAL_BASE range)
    U32 allocScratch();
    void freeScratch(U32 local);
    U32 allocF64Scratch();
    void freeF64Scratch(U32 local);
    U32 allocV128Scratch();
    void freeV128Scratch(U32 local);
    MMXRegPtr makeWasmMMXReg(U8 hwLocal, U8 emulatedReg);
    void emitZeroHigh64(MMXRegPtr reg);
    void emitI64ToMmxLocal(U32 local);
    void emitMmxLocalToI64(U32 local);

    // Common tail of every IfXxx: emit the WASM `if`. The condition is
    // already on the value stack.
    void finishIf();
    void emitMaterializedCondition(JitConditional cond, U32 conditionLocal);

    // Store a GP/scratch RegPtr into a CPU struct field (used to stage
    // mem-helper args — address/value — without touching lazy-flag state).
    void storeMemHelperField(U32 offset, RegPtr reg);
    // Flatten a MemPtr (base + index*scale + disp) into a single 32-bit
    // virtual-address scratch reg. Used by the emulated-memory read/write
    // overloads; the result feeds the MMU helper call.
    RegPtr memPtrToAddressReg(MemPtr address);

    // Called at the start of each IfXxx and at StartElse/EndIf: flush any
    // dirty GP/XMM regs to the CPU struct and invalidate the compile-time
    // load-cache. This keeps the two branches in sync: neither can assume a
    // local was populated by a load emitted in the other.
    void branchBoundary();

    // Self-modifying-code bailout check, emitted after a JIT-inline memory
    // write. If the write invalidated the active block (cpu->wasmJitBailout
    // set by the checking write helper), set cpu->eip to the next op and
    // exit so the dispatcher re-decodes. Uses lastCompiledOpLen captured
    // by preCompile.
    void emitArmSmcBailout();
    void emitBailoutCheck();
    void emitBranchBailoutCheck();
    void emitFunctionReturn();
    void emitBlockExit();
    void syncStateBeforeFaultingMemoryHelper();
    U32 lastCompiledOpLen = 0;
    bool m_emulatedCurrentOp = false;
    bool m_needsWasmMemoryPageArrays = false;
    DecodedOp* m_wasmBlockStartOp = nullptr;
    DecodedOp* m_currentWasmOp = nullptr;
    // FNV-1a hash over the block's decoded ops, accumulated by preCompile and
    // finalized in commitJIT. Combined with the block-start EIP it forms the
    // persistent-cache key for saved WASM modules (only meaningful while the
    // runtime persistence mode is active — see wasmJitPersistenceActive()).
    U32 m_preCompileBlockHash = 2166136261u;

    // Relocation slots for persistence-mode (relocatable) codegen. Instead of
    // embedding host DecodedOp pointers as i32.const (which would tie the
    // module to the compiling run), pointer fast paths read them from a
    // C++-owned per-block U32 array whose address arrives as the function's
    // second parameter (WASM_RELOC_LOCAL) on every call — per activation, so
    // nested guest execution can never alias another block's array.
    // Slot 0 is reserved for the block-start DecodedOp* (SMC arming); further
    // slots are appended in emission order by blockNext1/blockNext2/
    // JumpIfCondition. Every generated read guards relocBase != 0 and
    // slot != 0, falling back to the existing slow path — so a call that
    // passes relocBase = 0 (plain sessions, unresolved direct-call edges in
    // offline-merged groups) behaves exactly like the old relocatable
    // codegen. m_relocValues holds the values resolved against the current
    // session's decoded ops; commitJIT copies them into the long-lived array.
    std::vector<U32> m_relocValues;
    // Reserve slot 0 (block-start op) on first use.
    void ensureRelocSlot0();
    // Append a slot holding `value`, return its byte offset in the array.
    U32 addRelocSlot(U32 value);

    WasmEmitter m_emitter;

    // Type indices pre-registered for common helper signatures
    U32 m_typeVoidVoid  = 0;  // () -> ()
    U32 m_typeVoidI32   = 0;  // (i32) -> ()
    U32 m_typeI32Void   = 0;  // () -> i32
    U32 m_typeI32I32    = 0;  // (i32) -> i32
    U32 m_typeVoidI32I32= 0;  // (i32, i32) -> ()

    // Imported function indices
    U32 m_helperReadMemIdx  = 0;
    U32 m_helperWriteMemIdx = 0;
    U32 m_helperEmulateSingleOpIdx = 0;
    U32 m_helperGetNextOpIdx = 0;
    U32 m_helperSyncToHostIdx = 0;

    // Tracks which GP locals are loaded and which are dirty (need writeback)
    std::array<bool, WASM_GP_LOCAL_COUNT> m_gpLoaded{};
    std::array<bool, WASM_GP_LOCAL_COUNT> m_gpDirty{};
    bool m_preserveCpuRegisterState = false;
    DecodedOp* m_forwardedResultConsumer = nullptr;
    U32 m_forwardedResultEndEip = 0;
    U32 findFlagResultForwardEnd(DecodedOp* producer) const;
    // Actual published CPU state, distinct from the current flag formula.
    LazyFlagType m_publishedLazyFlagType = FLAGS_NULL;
    bool canKeepPublishedFlagType(DecodedOp* op) const;
    void pushLazyFlagResult();
    std::array<bool, 4> m_segLoaded{};
    std::array<bool, WASM_XMM_LOCAL_COUNT> m_xmmLoaded{};
    std::array<bool, WASM_XMM_LOCAL_COUNT> m_xmmDirty{};

    // Buffer used by getBufferSize/markBufferLocation for branch patching
    std::vector<U8>  m_patchBuffer;
    std::vector<U32> m_patchLocations;

    // Scratch allocation
    std::array<bool, WASM_TMP_LOCAL_COUNT> m_scratchInUse{};
    std::array<bool, WASM_F64_LOCAL_COUNT> m_f64ScratchInUse{};
    std::array<bool, WASM_V128_LOCAL_COUNT> m_v128ScratchInUse{};

    // The current block's WASM binary (set in commitJIT)
    std::vector<U8> m_wasmBinary;
    const char* m_abandonReason = nullptr;

    // Helper: emit code to sync all dirty GP and XMM registers back to CPU struct
    void syncDirtyRegsToHost();
    // Helper: emit code to load all GP registers from CPU struct
    void loadAllGPRegs();
};

// ---------------------------------------------------------------------------
// Emscripten JS interop for WASM module instantiation and calling.
// Declared here, implemented in jitWasmCodeGen.cpp as EM_JS functions.
// ---------------------------------------------------------------------------

// Compile and instantiate a WASM binary. Returns the wasmTable index of the
// compiled "execute" function (signature (cpu_ptr, relocBase) -> void), or
// -1 on failure.
// importFns: array of C++ function pointers that the module imports.
extern "C" int  boxedwine_wasm_instantiate(const void* bytes, int size,
                                            const void** importFns, int importCount);

#ifndef BOXEDWINE_MULTI_THREADED
extern "C" int boxedwine_wasm_instantiate_runtime_batch(const void* bytes, int size, const void** importFns, int importCount, int entryCount, int* outputSlots);
#else
enum WasmJitMtRuntimeGroupInstallResult : S32 {
    WasmJitMtRuntimeGroupInstallSuccess = 1,
    WasmJitMtRuntimeGroupInstallFailure = 0,
    WasmJitMtRuntimeGroupInstallOom = -1,
    WasmJitMtRuntimeGroupInstallBlocked = -2,
};

extern "C" int boxedwine_wasm_instantiate_runtime_group_mt(
    const void* bytes,
    int size,
    const void** importFns,
    int importCount,
    int* nextSlotPtr,
    U32 entryCount,
    int* outputSlots,
    U32 groupKind,
    U32 groupIdentity,
    U32 moduleId,
    U32 memoryId,
    U32 memoryIncarnation,
    S32 brokerEnabled,
    S32* lookupResultPtr);
extern "C" int wasm_jit_mt_register_group(const void* bytes, int size);
extern "C" void wasm_jit_mt_register_group_entry(int groupIdx, U32 eip, U32 blockHash, const char* exportName, U32 relocCount);
extern "C" S32 wasm_jit_mt_broker_validate_module(U32 moduleId, U32 memoryId, U32 memoryIncarnation);

struct WasmJitMtRuntimeBatchStatsSnapshot {
    U64 translatedFileBacked;
    U64 translatedAnonymous;
    U64 pendingEntries;
    U64 openBytes;
    U64 sealedGroups;
    U64 groupedModules;
    U64 groupedFunctions;
    U64 constructionAttempts;
    U64 constructionSuccesses;
    U64 maxFunctionsPerGroup;
    U64 countFlushes;
    U64 byteFlushes;
    U64 urgentFlushes;
    U64 processCapFlushes;
    U64 cancelledEntries;
    U64 permanentFailures;
    U64 groupedOomBlocks;
    U64 skippedConstructionAttempts;
    U64 groupInstanceCreations;
    U64 groupInstanceReuses;
    U64 groupedBrokerHits;
    U64 groupedLocalCompiles;
    U32 maxBlocks;
    U32 maxBatchBytes;
    U32 urgentPendingHits;
    U32 maxProcessOpenBytes;
};

extern "C" void wasm_jit_mt_copy_runtime_batch_stats(
    WasmJitMtRuntimeBatchStatsSnapshot* snapshot);
extern "C" void wasm_jit_mt_record_group_worker_event(U32 event);
#endif

// Release a compiled block (remove from wasmTable).
extern "C" void boxedwine_wasm_free_block(int tableIndex);

void wasmJitHandlePendingHit(CPU* cpu, DecodedOp* op);
#ifndef BOXEDWINE_MULTI_THREADED
bool wasmJitCompilationPaused();
#endif

#ifdef __TEST
extern "C" U32 wasmJitTestEmissionCount();
void wasmJitTestSetFailInvalidationPreparation(bool fail);
void wasmJitTestSetAbandonNextBlock(bool abandon);
bool wasmJitTestOpRunsInInterpreter(DecodedOp* op);
#endif

#if defined(__TEST) && !defined(BOXEDWINE_MULTI_THREADED)
struct WasmLoopMemorySites {
    U32 invariant = 0, sequential = 0, indexed = 0;
    U32 carried = 0, batched = 0;
    U32 versioned = 0, ramEntries = 0, lastBudget = 0;
    U32 hoistEntries = 0;
    U32 countedEntries = 0, countedPasses = 0;
};
WasmLoopMemorySites wasmJitTestLoopMemorySites();
extern "C" void boxedwine_wasm_test_force_next_module_oom();
extern "C" void boxedwine_wasm_test_reset_oom_state();

struct WasmJitBatchLimits;

void wasmJitTestEnableRuntimeBatching(bool enabled);
void wasmJitTestSetBatchLimits(const WasmJitBatchLimits& limits);
void wasmJitTestSetMappedFileKeyOverride(S32 mappedFileKey);
void wasmJitTestSetTinyAdditionalHits(U32 hits);
extern "C" void wasmJitTestFailBatchAfterSlots(S32 slotCount);
void wasmJitTestResetRuntimeBatching();
U32 wasmJitTestPendingCount();
bool wasmJitTestRelocAllocationTransfer();
U32 wasmJitTestSealedCount();
extern "C" U32 wasmJitTestRuntimeGroupCount();
extern "C" U32 wasmJitTestRuntimeModuleCount();
extern "C" U32 wasmJitTestRuntimeGroupIdForSlot(int tableIndex);
extern "C" U32 wasmJitTestRuntimeModuleAttemptCount();
extern "C" U32 wasmJitTestStandaloneModuleAttemptCount();
U32 wasmJitTestStandaloneModuleCount();
extern "C" U32 wasmJitTestRuntimeGroupReleaseCount();
U64 wasmJitTestPendingRawBytes();

struct WasmJitRuntimeStatsSnapshot {
    U64 translatedFileBacked = 0;
    U64 translatedAnonymous = 0;
    U64 standaloneModules = 0;
    U64 groupedModules = 0;
    U64 groupedFunctions = 0;
    U64 rawInputBytes = 0;
    U64 mergedBytes = 0;
    U64 countFlushes = 0;
    U64 byteFlushes = 0;
    U64 urgentFlushes = 0;
    U64 processCapFlushes = 0;
    U64 cancelledEntries = 0;
    U64 permanentFailures = 0;
    U64 tinyDeferred = 0;
    U64 tinyPromoted = 0;
    U64 oomPauses = 0;
    U64 blockedAttempts = 0;
    U64 oomRetries = 0;
    U64 oomResumptions = 0;
};

WasmJitRuntimeStatsSnapshot wasmJitTestGetRuntimeStats();
#endif

#if defined(__TEST) && defined(BOXEDWINE_MULTI_THREADED)
struct WasmJitBatchLimits;

struct WasmJitMtBrokerModuleRef {
    U32 moduleId = 0;
    U32 memoryId = 0;
    U32 memoryIncarnation = 0;
};

struct WasmJitMtBrokerStatsSnapshot {
    U32 memoryIncarnation = 0;
    U64 localCompiles = 0;
    U64 brokerHits = 0;
};

struct WasmJitMtThreadStartOwnerSnapshot {
    U32 memoryId = 0;
    U32 memoryIncarnation = 0;
};

struct WasmJitMtBrokerMainStatsSnapshot {
    U32 firstPublications = 0;
    U32 duplicatePublications = 0;
    U32 ownershipErrors = 0;
    U32 unknownModuleIds = 0;
    U32 scheduledDeliveries = 0;
    U32 deliveryFailures = 0;
    U32 purgedModules = 0;
    U32 liveRegistryModules = 0;
    U32 preloadAttempts = 0;
    U32 preloadCandidates = 0;
    U32 preloadSent = 0;
    U32 preloadSkippedHeld = 0;
    U32 preloadFailures = 0;
    U32 preloadOwnerMisses = 0;
    U32 preloadOomBlocks = 0;
    U32 staleIncarnationDrops = 0;
    U32 preloadModuleLimit = 0;
};

struct WasmJitMtRuntimeStatsSnapshot {
    U64 translatedFileBacked = 0;
    U64 translatedAnonymous = 0;
    U64 groupedModules = 0;
    U64 groupedFunctions = 0;
    U64 standaloneModules = 0;
    U64 rawInputBytes = 0;
    U64 mergedBytes = 0;
    U64 countFlushes = 0;
    U64 byteFlushes = 0;
    U64 urgentFlushes = 0;
    U64 processCapFlushes = 0;
    U64 cancelledEntries = 0;
    U64 permanentFailures = 0;
    U64 groupedOomBlocks = 0;
    U64 skippedConstructionAttempts = 0;
    U64 constructionAttempts = 0;
    U64 constructionSuccesses = 0;
    U64 maxFunctionsPerGroup = 0;
};

struct WasmJitMtRuntimeGroupConstructorStatsSnapshot {
    U32 moduleAttempts = 0;
    U32 instanceAttempts = 0;
};

struct WasmJitMtRetirementStateSnapshot {
    U32 retiredOwnerCount = 0;
    U32 retiredSlotCount = 0;
    U32 retirementPending = 0;
    U32 groupSlotOwnerCount = 0;
    U32 standaloneSlotOwnerCount = 0;
    U32 pendingBrokerReleaseCount = 0;
    U32 pendingBrokerReleaseSlots = 0;
    U64 pendingBrokerReleaseFingerprint = 0;
    U32 cpuActiveTableIndex = 0;
    U32 cpuActiveTableIndexLocal = 0;
    U32 cpuInCompiledCall = 0;
    U32 cpuCallsUntilQuiescence = 0;

    bool operator==(const WasmJitMtRetirementStateSnapshot&) const = default;
};

WasmJitMtBrokerModuleRef wasmJitTestGetMtBrokerSlotRef(int tableIndex);
WasmJitMtBrokerStatsSnapshot wasmJitTestGetMtBrokerStats(KMemory* memory);
WasmJitMtBrokerMainStatsSnapshot wasmJitTestGetMtBrokerMainStats();
void wasmJitTestResetMtBrokerStats();
bool wasmJitTestLazyInstallMtSlot(int tableIndex);
bool wasmJitTestWaitForMtBrokerDelivery(U32 moduleId);
int wasmJitTestInstantiateMtGroupEntry(U32 groupIdx, U32 entryIdx, KMemory* memory);
U32 wasmJitTestGetMtGroupModuleId(U32 groupIdx, KMemory* memory);
U32 wasmJitTestGetMtGroupRelocValue(int tableIndex, U32 relocIndex);
bool wasmJitTestSetMtGroupRelocValue(int tableIndex, U32 relocIndex, U32 value);
bool wasmJitTestHasMtSlotMetadata(int tableIndex);
U32 wasmJitTestGetMtGroupIndexForSlot(int tableIndex);
WasmJitMtRetirementStateSnapshot wasmJitTestGetMtRetirementState(CPU* cpu);
void wasmJitTestSetMtActiveSlot(CPU* cpu, int tableIndex);
void wasmJitTestReapMtRetiredSlots(KMemory* memory);
void wasmJitTestBeforeMtRetirementLock(void (*callback)(void*), void* arg);
void wasmJitTestRetireMtSlot(int tableIndex);
U32 wasmJitTestGetMtGroupInstanceIdentity(U32 groupIdx);
U64 wasmJitTestMtRuntimeGroupRetainedBytes();
bool wasmJitTestInstallMtRuntimeGroup(const std::vector<U8>& bytes, U32 entryCount, KMemory* memory, std::vector<S32>& slots);
extern "C" void wasmJitTestFailMtRuntimeGroupAfterSlots(S32 slotCount);
extern "C" U32 wasmJitTestMtRuntimeGroupConstructionCount();
extern "C" U32 wasmJitTestCurrentWorkerGroupInstanceCount();
extern "C" U32 wasmJitTestCurrentWorkerRuntimeGroupInstanceCount();
extern "C" void wasmJitTestForceNextMtRuntimeGroupInstanceOom(S32 enabled);
extern "C" void wasmJitTestResetMtRuntimeGroupConstructorStats();
WasmJitMtRuntimeGroupConstructorStatsSnapshot wasmJitTestGetMtRuntimeGroupConstructorStats();
bool wasmJitTestDropCurrentWorkerMtRuntimeGroupInstance(int tableIndex);
bool wasmJitTestClearCurrentWorkerMtSlot(int tableIndex);
bool wasmJitTestCanCurrentWorkerConstructFreshMtGroup(KMemory* memory);
bool wasmJitTestIsCurrentWorkerFreshMtGroupBlocked(U32 memoryId, U32 memoryIncarnation);
bool wasmJitTestSetMtPersistenceActive(bool active);
void wasmJitTestEnableMtRuntimeBatching(bool enabled);
void wasmJitTestSetMtBatchLimits(const WasmJitBatchLimits& limits);
void wasmJitTestSetMtMappedFileKeyOverride(S32 mappedFileKey);
void wasmJitTestCancelMtSealedEntryBeforePublish(S32 entryIndex);
void wasmJitTestReplaceMtMemoryBeforePublish(U32 address, DecodedOp** replacementOp);
void wasmJitTestSetMtPendingByteChargeOverride(U64 byteCount);
bool wasmJitTestAddMtSealedRequestForStats(KMemory* memory, U32 mappedFileKey,
    U32 entryCount);
bool wasmJitTestBrokerStatsSnapshotFailureCompletes();
bool wasmJitTestBrokerIncompleteStats(U32 expectedCreations,
    U32 expectedReuses, U32 expectedBrokerHits, U32 expectedLocalCompiles);
void wasmJitTestPauseNextMtGroupWorkerEvent();
bool wasmJitTestWaitForMtGroupWorkerEventPause();
void wasmJitTestReleaseMtGroupWorkerEvent();
void wasmJitTestResetMtRuntimeBatching();
bool wasmJitTestResetMtScheduleThreadPreloadStats();
U32 wasmJitTestMtPendingCount();
U32 wasmJitTestMtOpenCount();
U32 wasmJitTestMtSealedCount();
U64 wasmJitTestMtPendingRawBytes();
U32 wasmJitTestMtTranslationCount();
U32 wasmJitTestMtRuntimeGroupCount();
U32 wasmJitTestMtRuntimeModuleCount();
WasmJitMtRuntimeStatsSnapshot wasmJitTestGetMtRuntimeStats();
void wasmJitTestInvalidateMtBrokerMemory(KMemory* memory);
void wasmJitTestInvalidateMtBrokerMemoryId(U32 memoryId);
bool wasmJitTestWaitForMtBrokerPurge(U32 moduleId, U32 memoryId, U32 memoryIncarnation, S32* cachedModules);
void wasmJitTestSetMtBrokerDeliveryFailure(U32 moduleId, bool enabled);
S32 wasmJitTestSetMtModuleBrokerEnabled(S32 enabled);
U32 wasmJitTestSetMtNextModuleId(U32 nextModuleId);
U32 wasmJitTestReserveMtBrokerModule(KMemory* memory);
U32 wasmJitTestGetMtMemoryIncarnation(KMemory* memory);
void wasmJitTestPrepareMtThreadStart(void* startArg, KMemory* memory);
void wasmJitTestPrepareMtStaleThreadStart(void* startArg, KMemory* memory);
void wasmJitTestCancelMtThreadStart(void* startArg);
bool wasmJitTestTakeMtThreadStart(void* startArg, WasmJitMtThreadStartOwnerSnapshot* owner);
void wasmJitTestSetMtBrokerDeliveryOom(U32 moduleId, bool enabled);
void wasmJitTestSetMtBrokerCompileOom(U32 moduleId, bool enabled);
#endif

// The static OpCallback used as startJITOp for WASM-compiled blocks.
void OPCALL wasmStartJITOp(CPU* cpu, DecodedOp* op);

#endif // BOXEDWINE_WASM_JIT
#endif // __JIT_WASM_CODE_GEN_H__
