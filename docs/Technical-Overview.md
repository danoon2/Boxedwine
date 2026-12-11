# Technical Overview

Boxedwine runs 16-bit and 32-bit Windows applications by combining Wine with
an emulated 32-bit x86 Linux environment. Wine implements Windows APIs using
Linux userspace interfaces; Boxedwine supplies those interfaces and executes the
x86 code. The host can be Windows, macOS, Linux, or a browser.

```text
Windows application or game
        |
        v
Wine: Windows APIs, loaders, graphics and other services
        |
        v
Boxedwine: x86 CPU + Linux interfaces + filesystem + X11
        |                                  |
        v                                  v
Host services and storage          Host graphics or browser WebGL
```

This is a high-level picture: graphics, audio and other operations cross the
guest/host boundary through different paths. Boxedwine emulates the userspace
environment needed by applications; it does not boot a Linux kernel or emulate
an entire PC with virtual hardware.

## Execution

Wine and application code execute as guest x86 instructions. Boxedwine keeps
guest CPU and memory state and uses either an interpreter or a just-in-time
compiler (JIT), depending on the build. Native JIT backends generate code for
supported host architectures; browser builds can use a WebAssembly JIT.

[CPU emulation](CPUemulation.md) describes decoding, translation, memory,
threading and code invalidation.

## Linux environment

Boxedwine implements Linux system-call behavior and other services needed by
Wine, including processes, threads, memory mappings, files, sockets and signals.
It also implements parts of the X11 environment used by Wine's Linux graphics
driver. Some requests ultimately use host OS facilities, while others are
handled inside Boxedwine.

[Linux emulation](Linux-Emulation.md) explains these boundaries and where the
implementation lives.

## Files and Wine

A filesystem package supplies Linux userspace files and Wine. The current Wine
packages use Tiny Core Linux 15 as their base. An app has a writable environment
for its installed files, registry and saves; it can also access explicitly
mounted folders and disc images. Browser storage and host access differ from
native builds.

[Filesystem and Wine packages](Filesystem.md) explains ZIPs, writable roots,
mounts, disc images and browser storage.

## Graphics

Wine translates Windows graphics APIs such as Direct3D. Depending on the
configuration, Wine can use OpenGL or Vulkan; Boxedwine bridges the resulting
guest graphics calls and data to the host. Browser builds use WebGL and a
patched Wine graphics path for Direct3D 9 and earlier.

[Graphics and passthrough](Graphics.md) covers the OpenGL and Vulkan bridges,
WineD3D, DXVK and browser limitations.

## Further reading

- [Build Boxedwine](How-To-Build-Boxedwine.md) and [browser build details](../project/emscripten/buildInstructions.md)
- [Command-line options](../commandLine.txt) and [build flags](../buildFlags.txt)
- [Wine filesystem builder](../tools/buildWine/README.md)
- [Troubleshooting games and apps](Troubleshooting-Games-Apps.md)
