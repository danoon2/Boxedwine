# Building and testing SDL3

The standalone test builds Boxedwine's host thread, callback queue and main-thread
event pump with SDL3. It checks that dispatch preserves unrelated mouse events,
that workers wait for completion and that a rejected event releases the callback.


Run the commands below from the checkout root. The native source archive and
Mac framework are pinned in [sdl3.lock.json](../../../resources/sdl3.lock.json).

## Windows

Use a Visual Studio developer shell with CMake 3.24 or newer and a generator
that supports your Visual Studio version. Use a separate build directory for
each architecture. Replace `x64` with `Win32` or `ARM64` as needed.

```powershell
cmake -S project/shared/sdl3 -B tmp/sdl3/x64 -A x64 -DBOXEDWINE_SDL3_TESTS=ON
cmake --build tmp/sdl3/x64 --config Release --parallel
ctest --test-dir tmp/sdl3/x64 -C Release --output-on-failure
```

CMake fetches and verifies the source on first configure and reuses it in
the build directory. The test links SDL3 statically with the same runtime
as Boxedwine (`/MT` for Release, `/MTd` for Debug). To stage the headers,
library and license for another project, run
`cmake --install tmp/sdl3/x64 --config Release --prefix tmp/sdl3/sdk/x64/Release`.

## Linux

With SDL3 development files installed, run
`SDL_BACKEND=sdl3 bash tools/testing/opengl/runSDLCallbackTest.sh`.
The default backend is SDL3.

To test the pinned source on a host without SDL3, install the
[SDL Linux build dependencies](https://wiki.libsdl.org/SDL3/README-linux#build-dependencies)
including the XTest headers (`libxtst-dev` on Ubuntu). This builds a private
static library without replacing the system SDL.

```sh
cmake -S project/shared/sdl3 -B tmp/sdl3/linux -DCMAKE_BUILD_TYPE=Release -DBOXEDWINE_SDL3_TESTS=ON
cmake --build tmp/sdl3/linux --parallel
ctest --test-dir tmp/sdl3/linux --output-on-failure
```

## macOS

Run `SDL_BACKEND=mac-sdl3 bash tools/testing/opengl/runSDLCallbackTest.sh`.
The fetcher selects the universal macOS slice from the SDL3
XCFramework and verifies it in `lib/mac/SDL3.framework`. To check the
installation or cached disk image offline, run
`python3 project/mac-xcode/fetch_sdl.py --offline`.

## Emscripten

The branch SDK selects the port version. Emscripten 7.0.5 uses SDL 3.4.2.
The standalone callback test runs twice under Node, with SDL on the runtime
thread and on a proxied pthread. The integration test uses the real SDL input
handler in the multithreaded JIT test binary. It runs in its own process so
the next frame cannot mask a missed wake.

```bash
source tools/jenkins/emscripten-env.sh
SDL_BACKEND=wasm-sdl3 bash tools/testing/opengl/runSDLCallbackTest.sh
make -C project/emscripten testMultiThreadedJit
timeout 30s node project/emscripten/Build/TestMultiThreadedJit/boxedwine.js -sdl-wake
```
