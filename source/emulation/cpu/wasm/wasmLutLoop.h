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

#ifndef __WASM_LUT_LOOP_H__
#define __WASM_LUT_LOOP_H__

// Byte table-translate loop, as gcc emits for dst[x] = map[src[x]]:
//
//   head: add  d, 1
//         movzx t, byte [i + s]        ; source, i or s may be base/index
//         movzx u, byte [m + t + disp] ; 256-byte table; u may be t
//         mov   byte [d + disp], u8
//         add   i, 1
//         cmp   dword [bound], i
//         jg    head
//
// At the head the JIT calls wasmLutLoopRun, which runs all but the last
// iteration on plain RAM and advances d and i. The compiled loop then does
// the final iteration, so flags, t and u come out exactly as before. Anything
// unusual (special pages, a store that could change the bound or the table)
// makes the helper do less or nothing; the compiled loop does the rest.

struct WasmLutLoopMatch {
    int index;      // descriptor passed to wasmLutLoopRun
    U32 regs;       // GP registers the helper reads
    U32 written;    // GP registers it advances (d and i)
};

// Returns true and fills match when the ops from head form the loop above.
bool wasmLutLoopMatch(DecodedOp* head, U32 headEip, U32 lastOpEip, WasmLutLoopMatch& match);
void wasmLutLoopRun(CPU* cpu, U32 index);
// Iterations the helper has run since startup (tests).
U64 wasmLutLoopTestIterations();
void wasmLutLoopTestSetMatch(bool on);

#endif
