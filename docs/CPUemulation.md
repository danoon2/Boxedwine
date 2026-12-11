# CPU Emulation

Boxedwine executes the 32-bit x86 code used by its Linux userspace and Wine,
including x86 code in 16-bit and 32-bit Windows programs. The host may use a
different architecture. Even on x86 hosts, Boxedwine must maintain the guest's
CPU state, process address spaces and Linux behavior rather than simply call a
guest program as a host function.

The main implementation is under [source/emulation/cpu](../source/emulation/cpu).
The selected CPU core depends on the target and build configuration.

## Decode and execute

The decoder turns guest instruction bytes into `DecodedOp` records. The normal
CPU executes decoded operations with C++ handlers and reuses decoded code while
it remains valid. It supplies an interpreter path as well as handling for
operations that a JIT backend delegates to it. See [decoder.cpp](../source/emulation/cpu/decoder.cpp)
and [normalCPU.cpp](../source/emulation/cpu/normal/normalCPU.cpp).

The CPU state includes general-purpose registers, instruction pointer, flags,
segment state and floating-point/vector state. Instructions must reproduce x86
behavior, including 16-bit modes and exceptions, not just the common 32-bit
integer instructions. Some flag calculations are deferred until needed; changes
to execution paths must preserve the flags visible to subsequent instructions.

## Native JIT

The JIT translates guest operations into host instructions at runtime and caches
the resulting code. Frequently executed guest code can then avoid repeated
interpreter dispatch. Shared code generation and block lifecycle live in
[jit](../source/emulation/cpu/jit); host-specific generators are in
[x32](../source/emulation/cpu/x32) and [armv8](../source/emulation/cpu/armv8).
The x86 family covers different host builds; ARMv8 is the 64-bit ARM backend.

The compiler can combine multiple decoded operations and follow some direct
control flow within a compiled region. Indirect branches, calls, returns and
other boundaries require special handling; it should not be assumed that every
translated region corresponds to a complete guest function. Instructions that
cannot be emitted directly can use helpers or interpreter fallback.

The [Linux Makefile](../project/linux/Makefile) shows which JIT and threading
flags are selected for its supported host architectures. Other platforms have
their own build configurations.

## WebAssembly JIT

The browser supports both interpreter and WASM JIT targets. The JIT emits
WebAssembly for guest code at runtime. A compiled block starts as a small Wasm
module and can be installed on its own or grouped with others. The runtime
connects its exported functions to the Emscripten function table. Guest register
values can be held in Wasm locals and synchronized with CPU state when needed;
helpers and interpreter fallback handle operations that are not emitted inline.

Both single-threaded and multithreaded JIT builds are available. The latter
must also coordinate compilation, shared memory and guest memory ordering across
workers. Optional cache and profiling workflows are described in the
[Emscripten build instructions](../project/emscripten/buildInstructions.md).
The backend and its design notes are in [jitWasmCodeGen.h](../source/emulation/cpu/wasm/jitWasmCodeGen.h).

## Guest memory and changing code

Guest addresses are not generally host pointers. The software memory manager
tracks guest pages, permissions, mappings and shared or copy-on-write memory.
Some builds use faster page caches or linear-memory paths; operations that need
special handling fall back to the memory manager. The WASM JIT has its own
inline page lookup and uses helpers for cases that cannot safely use that path.

Programs can write to memory that has already been decoded or compiled. Code
page writes must invalidate affected cached operations and translated code so a
later execution observes the new bytes. Memory faults and exceptions must also
leave enough guest state to report the correct failure or resume execution.
See [softmmu](../source/emulation/softmmu) and
[soft_code_page.cpp](../source/emulation/softmmu/soft_code_page.cpp).

## Threading and tests

Single-threaded builds schedule guest threads cooperatively. Multithreaded
builds use host threads and synchronization, while still preserving guest
process and memory semantics. Atomic instructions, code changes and shared
memory therefore need attention in both the interpreter and JIT paths.

CPU regression tests are under [source/test](../source/test); native and
browser test targets are defined by their respective projects. See the
[browser test instructions](../project/emscripten/buildInstructions.md) and
[BUILD.md](../BUILD.md) for current build and test commands. Results depend on
the core and configuration tested: a passing interpreter test alone does not
prove every JIT backend behaves identically.
