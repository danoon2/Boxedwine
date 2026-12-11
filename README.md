# Boxedwine

Boxedwine is an emulator that runs Windows applications.  It achieves this by running a 32-bit version of Wine, and emulating the Linux kernel and CPU.  It is written in C++ with SDL and is supported on multiple platforms.

Boxedwine is open source and released under the terms of the GNU General Public License v2 (GPL).

## Features

- Runs 16/32-bit Windows programs
- Works on Windows, MacOSX, Linux, and Web
- Apps and games using OpenGL, Direct3D and Vulkan are supported

## New Version 26R2 (26.1.1)
- About 2x faster than 26R1 for all platforms except Win32.
- Added a WASM JIT for single-threaded and multi-threaded browser builds.
- Added Direct3D support for WASM/Web builds up to Direct3D 9.0c.
- Added native UIs for Windows, macOS, and Linux.
- Added CD/DVD support for ISO and BIN/CUE images.
- Mac OpenGL now works with frame buffers and will use the native OpenGL driver instead of OSMesa.

## New Version 26R1
- 50% Faster for all platforms except WASM.  Uses 20% less memory for 64-bit builds.
- Added Wine 11 support
- Added OpenGL on top of D3D12 for Windows ARM64 build
- Improved audio for Web builds, still not perfect

## Some of the Game Fixes in 26R2
- MechCommander 2 — Fixed a DirectPlay startup problem.
- Star Wars: Force Commander
- Links 2003 — Fixed a Quick Start crash after the course finished loading.
- RalliSport Challenge — Fixed a freeze at the main menu by adding the missing WAV playback support to the file system.
- The Movies — Fixed installer media access and issues that prevented startup.
- The Sims 3 — Improved startup and launcher loading, and fixed fullscreen gamma handling.
- System Shock 2 — Added the display modes needed by the browser build and fixed AVI playback when an Indeo codec is installed.
- Tropico — Fixed a missing mouse cursor.
- Z: Steel Soldiers — Fixed missing intro and exit screens.
- Robot City — Fixed a crash on exit and improved CD-ROM and 8-bit display handling.

## Platforms being tested
- Emscripten (WASM)
- Linux 64-bit x86/Arm64
- MacOSX (ARM)
- Windows 32-bit
- Windows 64-bit x86/Arm64


## Performance

![This is an image](cinebench.jpg)

x64/Win64 Windows 11 on Intel i7-14700 (28 core)

||25R1|26R1|26R2
|---|---|---|---|
|Quake 2 800x600 Software|79 fps|73 fps|153.7 fps
|Cinebench 11.5 CPU Test|6.15|10.02|15.51

ArmV8 Windows 11 Snapdragon X - X126100 (8 core)

||25R1|26R1|26R2
|---|---|---|---|
|Quake 2 800x600 Software|46.3 fps|57.2 fps|91.4 fps
|Cinebench 11.5 CPU Test|1.85|4.14|8.35

ArmV8 Mac OS Mac Mini M4 (10 core)

||25R1|26R1|26R2
|---|---|---|---|
|Quake 2 800x600 Software|74.6 fps|84.3 fps|185.5 fps
|Cinebench 11.5 CPU Test|3.16|4.71|8.53

## Documentation

- [Upcoming Features](docs/Roadmap-Features.md)
- [Troubleshooting Games/Apps](docs/Troubleshooting-Games-Apps.md)
- [How to Build Boxedwine](docs/How-To-Build-Boxedwine.md)
- [Technical Overview](docs/Technical-Overview.md)
