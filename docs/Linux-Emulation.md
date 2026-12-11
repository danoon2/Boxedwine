# Linux Emulation

Wine in Boxedwine is a Linux userspace program. Boxedwine executes its x86
instructions and implements the Linux-facing behavior it needs, regardless of
the host OS. It does not start a Linux kernel or reproduce an entire PC. This
lets the same guest environment run on Windows, macOS, Linux and in a browser,
but compatibility depends on the interfaces Boxedwine implements.

## System calls

When guest code requests a Linux system call, Boxedwine dispatches it to its
own implementation. The handler reads guest arguments, performs or translates
the operation, and returns a result in guest form. This is an emulation boundary:
guest file descriptors, addresses, structures and errors cannot generally be
passed directly to the host unchanged.

The dispatcher and syscall categories are in [syscall.cpp](../source/kernel/syscall.cpp).
The surrounding [kernel implementation](../source/kernel) includes processes,
threads, file descriptors, sockets, signals, timers, polling and synchronization.
Some operations use host facilities; others are represented by Boxedwine
objects. Implemented behavior and platform capabilities determine which Linux
programs work.

## Processes, threads and memory

Wine starts multiple guest processes and threads. Boxedwine tracks their IDs,
CPU state, open objects and address spaces. Guest memory mappings and permissions
are maintained by the software MMU; process cloning and shared address spaces
must preserve the distinctions expected by Linux and Wine.

Single-threaded builds schedule guest threads within the emulator. In
multithreaded builds, guest execution can use host threads, with synchronization
around shared emulator state. Guest signals and faults must be delivered with
the correct guest context even when a JIT is running. See
[kprocess.cpp](../source/kernel/kprocess.cpp), [kthread.cpp](../source/kernel/kthread.cpp),
[kscheduler.cpp](../source/kernel/kscheduler.cpp), and
[CPU emulation](CPUemulation.md).

## Files, devices and networking

Boxedwine presents a guest filesystem assembled from ZIPs, writable storage,
mounts and virtual nodes. Wine uses it for Linux libraries and its Windows
prefix. See [Filesystem and Wine packages](Filesystem.md) for details.

Guest sockets and other kernel objects are likewise managed by Boxedwine. The
available host networking facilities differ between native and browser builds;
browser applications cannot assume unrestricted native TCP/UDP access. The
optional [browser networking tools](../project/emscripten/network-apps/README.md)
describe the WebSocket gateway and examples.

## Display and input

Wine's Linux graphics driver expects X11 behavior. Boxedwine implements an X11
environment in [source/x11](../source/x11) and connects window presentation
and input to the host through platform code, including SDL. This is separate
from the OpenGL and Vulkan bridges described in [Graphics and passthrough](Graphics.md).
Focus, window lifetime, pointer grabs and events all affect application
compatibility even when rendering itself works.

## Scope

Boxedwine implements the subset of Linux behavior needed by its supported
workloads; it is not a complete Linux distribution or a general-purpose VM.
Behavior can vary with the engine, Wine filesystem and host platform. For
standalone options, see [commandLine.txt](../commandLine.txt); the
[filesystem builder](../tools/buildWine/README.md) documents how Wine packages
are produced.
