# OpenGL Marshal Test

`runBrowserTest.py` and `runEGLBrowserTest.py` now save the shared runtime/root
identity in `build-identity.json`, their manifest and the launch URL's `buildid`.
Use `--build-commit FULL_OBJECT_ID --build-source-dirty true` for known build
labels; otherwise provenance remains explicitly unknown. Every runtime input
is checked before and after the run. A changed input invalidates the result.
Generic EGL roots may omit WineD3D and record that absence explicitly.

Small Win32/WGL OpenGL test harness for exercising API shapes that are easy to
mis-marshal in BoxedWine.

Coverage currently includes shader string arrays, uniform getters, uniform
matrix shapes, 1D/2D/3D/array texture upload/readback, compressed texture
readback, DSA/EXT texture readback, texture subimage upload/readback/copy paths,
texture parameter getters, texture parameter vector inputs, fixed-function
texenv/texgen/light/material getters, fixed-function texenv/texgen vector
inputs, fixed-function light/material vector inputs, pixel/evaluator map getters,
pixel map vector inputs,
evaluator map vector inputs, evaluator coordinate vector inputs, framebuffer texture readback,
pixel pack/unpack state, selection/feedback buffer copy-back, clip-plane and
polygon-stipple copy-back, fog vector inputs, fog and pixel-transfer state
getters, pixel buffer object pack/unpack paths, buffer subdata readback, mapped
buffer writes, buffer allocation/orphaning/growth, client pointer getters,
texture object array APIs,
fixed-function current color/index/edge vector inputs, fixed-function matrix
vector inputs, fixed-function texcoord/raster-position vector inputs,
immediate-mode vertex vector inputs, rect vector inputs, interleaved client
arrays, `glArrayElement`, `glReadPixels`,
`glReadnPixels`, page-boundary draw-pixels/bitmap paths, page-boundary client
arrays, draw-range/base-vertex-elements, multi-draw-arrays, and
multi-draw-elements pointer arrays. A small Linux guest EGL test also verifies
that BoxedWine can create and bind a real OpenGL ES pbuffer context through the
guest `libEGL.so.1` stub, then run GL clear/readback and shader-source compile
calls on that ES context. It also links an ES2 shader program, uploads vertex
data through a VBO, draws into the pbuffer, uploads/samples a texture, and
verifies the rendered pixels. The VBO draw creates and activates a secondary
EGL context after enabling its position array, then returns to the original
context and verifies that the array remains enabled and the draw still works.

Browser presentation regression: launch the Tomb Raider III demo with a fresh
Wine prefix (`storage=memory` on its demo URL), click **OK** in the welcome
dialog, and verify that the graphics setup dialog and its background render.
Then accept the graphics settings and verify that the game replaces the GDI
dialog. Wine's graphics probes create, bind, and destroy GL contexts without
presenting a frame. These contexts must not hide GDI, and their GL state must
not affect GDI drawing. Browser GDI uses the separate 2D presentation canvas;
single-threaded guest GL takes over on its first buffer swap.

Continue into the jungle in the single-threaded Tomb Raider III demo and check
Lara's shadow and the edges of the foliage. The shadow should darken the ground
while preserving its texture, and leaves should not have pale outlines. The
SDL WebGL canvas uses `alpha: false`, matching the direct WebGL path, so the
browser displays guest RGB without interpreting guest framebuffer alpha as page
transparency. The black CSS background covers the area before initialization;
it cannot make premultiplied pixels with RGB greater than alpha composite
reliably. Keep the separate GDI presentation canvas transparent when GL is visible.

In the single-threaded 3DMark2001 SE demo, start the benchmark and verify that
**Game 1 - Car Chase - Low Detail** shows its loading background image as well as
the white text and sponsor logo, then check that the 3D scene renders. On macOS,
check on a physical monitor as well as VNC without restarting Chrome. The former
alpha-enabled canvas could display RGB with zero alpha over VNC but turn those
same pixels black on the monitor.

## Build

From the repository root:

```powershell
& 'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe' `
  'tools\testing\opengl\OpenGLMarshalTest.sln' `
  /p:Configuration=Debug /p:Platform=x64 /p:PlatformToolset=v143
```

You can also open `OpenGLMarshalTest.sln` directly in Visual Studio.

The Linux guest EGL test can be built from WSL or another shell with 32-bit gcc
support:

```bash
cd tools/testing/opengl
bash build_egl_real_es_context_test.sh
```

This rebuilds and stages `libEGL.so.1`, `libGLESv2.so.2`, and `libGL.so.1`
beside the test. It needs 32-bit gcc plus EGL/GLES2 and desktop GL headers.
The test calls the actual libraries, including `eglGetProcAddress`, and repeats
EGL/GL callbacks past the JIT warmup threshold.

Check the guest calling convention natively in WSL, without a graphics driver:

```bash
bash tools/testing/opengl/run_egl_calling_convention_test.sh
```

This intercepts `int99` in the built 32-bit libraries and checks callback
indices, argument slots, return values, extension wrappers, 64-bit timeouts,
float arguments, and EGL/GLX proc-address lookup. Expected result:
`PASS EGL/GLES calling convention (20 callbacks)`.

## Initial drawable state

`WGLInitialDrawableStateTest.c` checks that a context's first binding sets its
viewport and scissor rectangle to the guest window dimensions. It also draws
into the far corner without setting either rectangle, then verifies that
rebinding, changing drawables and switching contexts preserve explicit state.
This catches the small lower-left intro/menu rendering in Alone in the Dark:
The New Nightmare when a host bootstrap window's 120x100 state leaks through.
The initial state follows the first-drawable rule in the
[GLX specification](https://registry.khronos.org/OpenGL/specs/gl/glx1.3.pdf).

Build a 32-bit Windows executable from WSL:

```sh
i686-w64-mingw32-gcc -Wall -Wextra -Werror -O2 \
    tools/testing/opengl/WGLInitialDrawableStateTest.c -lopengl32 -lgdi32 \
    -o InitialDrawableStateTest.exe
```

Run it on Windows as a control, then through `/bin/wine` in Boxedwine with the
same executable and an 800x600 or larger desktop so both decorated windows fit.
The optional first argument is a log path (default:
`initial-drawable-state.log`). Require the final `PASS initial drawable state
(0 failures)` line; the emulator's process exit code alone is not the oracle.
No visible window or screenshot capture is needed.

## Automatic mipmap capability

`WGLAutomaticMipmapTest.c` checks the desktop `GL_SGIS_generate_mipmap`
advertisement and its texture behavior. It verifies generated levels after an
upload, regeneration after a base-level update, and preservation after disabling
automatic generation. The extension uses existing texture parameter calls, with
no new entry points, as specified by
[SGIS_generate_mipmap](https://registry.khronos.org/OpenGL/extensions/SGIS/SGIS_generate_mipmap.txt).

Build it in WSL:

```sh
i686-w64-mingw32-gcc -Wall -Wextra -Werror -O2 \
    tools/testing/opengl/WGLAutomaticMipmapTest.c -lopengl32 -lgdi32 \
    -o AutomaticMipmapTest.exe
```

Run the executable on a desktop OpenGL host that
advertises the extension, then run the same executable through `/bin/wine` in
Boxedwine. The first argument is the report path. Require the final
`PASS automatic mipmap (0 failures)` line; process exit code alone is not the
oracle. This is a native compatibility-context test, not a WebGL test.

## ARB shader handles on macOS

`WGLARBShaderHandleTest.c` exercises the pointer-to-integer handle mapping used
by the native Mac runtime. It requires a nonzero first program handle, checks
shader and fixed-function pixels when switching to and from program zero, and
retains 2,052 live objects across two handle-table expansions. It also checks
that deleted slots can be reused. Zero must mean no program, as specified by
[ARB_shader_objects](https://registry.khronos.org/OpenGL/extensions/ARB/ARB_shader_objects.txt).

```sh
i686-w64-mingw32-gcc -Wall -Wextra -Werror -O2 \
    tools/testing/opengl/WGLARBShaderHandleTest.c -lopengl32 -lgdi32 \
    -o ARBShaderHandleTest.exe
```

Run the same executable through `/bin/wine` in the native Mac runtime. The
optional first argument is the report path. Require `PASS ARB shader handles
(11 checks)`; the emulator's exit code alone is not the oracle. A Windows host
run is a useful control, but does not exercise Mac pointer-handle marshalling.
The previous runtime fails the first nonzero-handle check before reaching its
unsafe table growth. No visible window is required.

## Run

```powershell
tools\testing\opengl\x64\Debug\OpenGLMarshalTest.exe
```

Useful options:

```text
--list              List tests
--test <name>       Run one test
--log <path>        Write a log file
--quiet             Do not write test output to stdout
--benchmark-client-arrays  Measure repeated client-array draws (opt-in)
```

Tests report `PASS`, `FAIL`, or `SKIP`. Extension-dependent paths skip cleanly
when the host OpenGL driver does not expose the required functions.

When running inside Wine/BoxedWine, use `--quiet --log opengl-test.log` if the
console path emits cursor-control escape sequences.

The client-array benchmark runs three trials with a 1 KiB contiguous control
and 64 KiB, 1 MiB, and 4 MiB fragmented allocations. It compares a VBO control,
one client attribute, two
overlapping interleaved attributes, and interleaved data modified between draws.
Each trial warms the draw path, times 4096 draws for the smaller allocations
or 256 draws for the larger ones with `QueryPerformanceCounter`
and `glFinish`, and verifies the rendered pixel. Trial order alternates.
Only three vertices near the end of each allocation are drawn, deliberately
stressing the marshalled span while keeping GPU geometry work small. This is a
worst-case diagnostic, not a prediction of game FPS. Keep the browser foreground,
avoid other GPU workloads, and compare repeated runs of the same build mode.
The benchmark is excluded from the normal test suite and has no timing pass/fail
threshold. Example: `OpenGLMarshalTest.exe --benchmark-client-arrays --log arrays.log`.

For F-16's missing or flickering psVoodoo overlays, run
`mapped-buffer-rebinding` and `mapped-buffer-rebinding-arb`. These map two
buffers through one target, unmap/remap the first, and verify that the second
keeps its pointer and data, including when rebound through another target.
The core test also checks partial-range mappings.

For Motorhead's Mesa D3D12 crash or corrupted triangles, run
`persistent-buffer-subdata` and `persistent-buffer-subdata-arb`. These upload
vertices into a coherently and persistently mapped buffer, reuse the range
between draws, and check pixels, byte readback, nonzero mapping offsets, and
immutable-storage validation. Mesa D3D12 25.0.0, 26.0.3, and 26.2.4 reject the
direct mapping used internally by BufferSubData: Gallium threading can crash,
while disabling it can silently lose uploads. Boxedwine writes through the
existing coherent mapping on this renderer and waits for earlier draws first.
Other renderers and ordinary unmapped uploads keep the usual driver path.

For DSA texture uploads through pixel unpack buffers, run
`dsa-texture-subimage2d-pbo-offset` and `ext-texture-subimage2d-pbo-offset`.
Both test zero and nonzero offsets into a pixel unpack buffer with the texture
unbound. Treating these offsets as guest-memory pointers breaks uploads.
The corresponding `*-page-boundary` tests cover uploads from
guest memory without a pixel unpack buffer bound.

## Emscripten browser regressions

`wgl-context-lifecycle` creates a secondary WGL context, switches between it
and the primary context, reports whether GL state is isolated or shared,
deletes the secondary context, and verifies the primary context remains
usable. Emscripten currently uses one underlying WebGL context for multiple
Wine WGL handles, so browser runs report the shared state model.

`wgl-context-thread-switch` releases the primary WGL context from the main
guest thread, makes it current on a Win32 worker thread, changes GL state,
releases it, and makes it current on the original thread again. This covers
the BoxedWine guest-thread transition. Single-threaded builds must pass.
Pthread builds execute the attempted migration and report a targeted skip
when Emscripten rejects moving a direct OffscreenCanvas context away from its
owning host pthread; other failure stages still fail.

`webgl-context-loss-restore` renders to fresh GL resources, asks the browser
harness to force `WEBGL_lose_context`, requires both browser loss and restore
events, verifies guest clear and texture-creation calls fail safely while the
context remains lost, then creates fresh resources and verifies a pixel after
restoration in single-threaded builds. The browser waits for the guest's lost-
context probe before requesting restoration, and the runner enforces the event
ordering. The lost-state probe permits `glGenTextures()` to reserve a nonzero
name, but requires `glIsTexture()` to remain false and `glGetError()` to report
context loss. It deletes that name before authorizing restoration: WebGL objects
created while lost are invalid, including when passed to deletion after restore.
The test also checks restoration and fresh-resource cleanup errors before any
helper can drain them. Pthread builds report a targeted skip because the
direct OffscreenCanvas context's owning guest pthread does not return to the
browser event loop while it is running, so it cannot receive loss/restoration
events in time. Supporting that case requires a cooperative host-thread design.

`readbuffer-yield-replay` is a browser-only regression for the
single-threaded yield between guest `glReadBuffer()` and `glReadPixels()`.
The guest renders a known FBO color, selects `GL_COLOR_ATTACHMENT0`, prints an
arm marker, and sleeps. The browser harness then changes the underlying WebGL2
read buffer to `NONE`. The resumed guest read must still return the expected
pixel because BoxedWine replays its remembered guest read-buffer selection in
the same host callback as `glReadPixels()`.
This page-mutation probe accepts only `--build-mode st` and `st-jit`; the CLI
rejects pthread modes because their direct WebGL context belongs to a worker.

`framebuffer-read-draw-switch-orientation` creates two texture-backed FBOs,
binds different objects to `GL_DRAW_FRAMEBUFFER` and `GL_READ_FRAMEBUFFER`,
and switches them in both directions. Asymmetric quadrant clears verify that
draws and reads continue to use the selected object and that lower-left guest
coordinates keep their orientation. Browser runs reject a skipped test.

`buffer-lifecycle-growth` uploads an array buffer, applies a partial update,
orphans it with `bufferData(NULL)`, updates the orphan, and grows it with a new
upload. Native OpenGL verifies the defined payload ranges. Browser runs also
require one exact 256-byte zero-filled safety tail after every allocation and
reject a skipped test. BoxedWine supplies Wine's desktop
`glGetBufferSubData[ARB]` entry points through WebGL 2 `getBufferSubData()` so
the guest can verify the actual bytes. The page wrapper owns padding for ST and
ST-JIT (including both Emscripten typed-array overloads); the C++ marshaller
owns it for worker-hosted MT and MT-JIT contexts.

`client-array-memory-reuse` grows a fragmented client vertex array beyond
128 KiB, updates its contents, decommits and recommits its tail page without
respecifying the array pointer, and uploads the same allocation to a VBO.
It also leaves an unrelated VBO bound during client draws and places the final
strided vertex next to an uncommitted guard page, including half-float and packed
attributes where supported. Each phase checks the rendered
pixel, and the test checks that pointer refresh preserves the buffer binding.
This catches stale host pointers, overreads after the final vertex, and uploads
that assume a native first page makes the entire guest range contiguous.

`client-array-shared-copy` verifies overlapping position/colour ranges whose
last value ends at a guard page. It checks span growth, changes to both
attributes, switching the copy owner to a VBO and back while preserving the
buffer binding, and decommitting/recommitting the shared tail page. Copies may
be shared within a draw, but the next draw must always observe current data.

Native builds with an active single-offset linear mapping use that mapping for
compatible GL arrays, vertex spans, uploads, and readbacks. The memory helper
prepares lazy/file pages and copy-on-write destinations before native code can
access them. Unrepresentable mappings (including some driver-owned memory and
protected code pages) retain the existing fallback. Pointer arrays and elements
whose guest/host widths differ still require conversion. The fast path is
compiled out on 32-bit hosts and Emscripten, and is inactive when native linear
memory is disabled.

The core test executable's `-list` includes `Test OpenGL linear-memory spans and
fallback`, `Test OpenGL linear-memory COW and code writes`, and `Test OpenGL guest
pointer widths`. Run these with linear memory enabled and with
`-disableLinearMemory`; the span test verifies pointer identity as well as data,
first-touch file mappings, page reuse, permissions, and native-memory fallback.
The width test covers signed pointer-sized arrays, pointer tables, buffer offsets,
and four-byte guest output slots. Rendering coverage includes the client-array
tests above, `readpixels-page-boundary`, `pbo-readpixels`, shader string arrays,
and the `bind-*-range-page-boundary` tests.

`element-buffer-client-array-max-index` combines a page-boundary client vertex
array with an element-array buffer. It verifies
nonzero element-buffer offsets, unsigned byte/short/int index widths, a partial
index-buffer update, and sizing client uploads from the maximum referenced
vertex rather than the draw's index count. Browser runs reject a skipped test.

`dynamic-buffer-map-sync` exercises discard-style mapped vertex and element
buffers, a non-overlapping explicit vertex-buffer update, and split explicit
element-buffer flushes. It verifies both rendered output and synchronization of
mapped indices with the client-array maximum-index shadow. Browser runs reject
a skipped test.

`texture-level-update-mipmap-row-pitch` allocates a nonzero mip level, updates
one texel from a padded source row with unpack skips, and verifies through FBO
readback that the update preserves the level size and untouched texels. It then
generates and checks the complete mip chain. Browser runs reject a skipped test.

`compressed-texture-capabilities` compares the advertised S3TC extension with
the compressed-format list, rejects an invalid format, and, when S3TC is
available, uploads, partially updates, and samples known DXT1, DXT3, and DXT5
blocks. When S3TC is unavailable it instead verifies that a DXT1 upload is
rejected. Browser runs reject a skipped test.

Build the Win32 Release target, then run:

```powershell
python tools\testing\opengl\runBrowserTest.py --headless
```

Select a context regression and Emscripten target with:

```powershell
python tools\testing\opengl\runBrowserTest.py --headless `
  --test wgl-context-lifecycle --build-mode st
python tools\testing\opengl\runBrowserTest.py --headless `
  --test wgl-context-thread-switch --build-mode mt
```

`--build-mode` accepts `st`, `mt`, `st-jit`, or `mt-jit`. The runner defaults
to the original `readbuffer-yield-replay` test on the single-threaded non-JIT
build, `boxedwine.3.zip`, and
`tools\testing\opengl\Win32\Release\OpenGLMarshalTest.exe`. Override these with
`--build-dir`, `--filesystem`, or `--test-executable`. Run artifacts are
written under
`~/.cache/boxedwine/openglTests/runs/<timestamp>` and include the manifest,
OpenGL output, browser payload, Chrome log, HTTP log, and generated app ZIP.
The parser also requires the browser mutation marker, so a missing or broken
mutation cannot produce a false pass.

Run the EGL ES context test directly as a Linux guest program:

```powershell
New-Item -ItemType Directory -Force tmp\egl-validation\root | Out-Null
project\msvc\BoxedWine\x64\Release\BoxedWine.exe `
  -root "$PWD\tmp\egl-validation\root" `
  -zip "$env:APPDATA\Boxedwine\FileSystems2\TinyCore15Wine11.0.zip" `
  -mount "$PWD\tools\testing\opengl\Win32\Release" /egl-test `
  -env LD_LIBRARY_PATH=/egl-test/lib `
  /egl-test/EGLRealESContextTest
```

Expected result: `PASS real ES pbuffer context, VBO draw, and texture sample`.
Set the host environment variable `BOXEDWINE_GL_INT99_SLOW=1` to repeat through
the generic native JIT interrupt handler; remove it afterward.

After building the desired Emscripten target, run the same EGL guest test in
headless Chrome:

```powershell
python tools\testing\opengl\runEGLBrowserTest.py --build-mode st
```

`--build-mode` accepts `st`, `mt`, `st-jit`, and `mt-jit`. Use `--filesystem`
to select another guest filesystem ZIP. Artifacts go under `tmp/egl-validation`
by default, with a separate browser profile per run. The guest test checks
core GL function lookup before context creation (matching Wine startup),
initial vertex-array state, and that creating a secondary context preserves the
current context and its GL state, in addition to rendering and ABI checks.
Add `--use-filesystem-libraries` to validate the libraries packaged in that ZIP
instead of overlaying the locally built GL/EGL/GLES stubs.

The native desktop GL resize regression covers an EGL/X11 window shrinking and
growing before its first presentation, then resizing again while visible:

```powershell
wsl -e bash -lc 'cd /mnt/c/Boxedwine2/tools/testing/opengl && bash build_egl_window_resize_test.sh'
project\msvc\BoxedWine\x64\Release\BoxedWine.exe `
  -root "$PWD\tmp\egl-validation\root" `
  -zip "$env:APPDATA\Boxedwine\FileSystems2\TinyCore15Wine11.0.zip" `
  -mount "$PWD\tools\testing\opengl\Win32\Release" /egl-test `
  -env LD_LIBRARY_PATH=/egl-test/lib `
  /egl-test/EGLWindowResizeTest
```

It measures rendered sample counts to check the actual native framebuffer size,
checks `eglQuerySurface`, and verifies that resizing preserves the GL viewport.
Expected: `PASS EGL window resize before and after first presentation`.
This test requires desktop GL occlusion queries and is not a WebGL test.

The same build script also builds `EGLSwapIntervalTest`. Run it with the same
native command, replacing `/egl-test/EGLWindowResizeTest` with
`/egl-test/EGLSwapIntervalTest`. It measures actual swap durations, checks the
default interval of one, disabling VSync, clamping to the advertised range,
independent surface state across context switches, errors, and unpaced pbuffers.
Expected: `PASS EGL swap interval pacing, clamping, surface state, and errors`.

Native SDL EGL windows honor the guest's swap interval. Synchronized windows
also default to a 60 FPS compatibility limit, since some old games advance
animation once per frame even on a 240 Hz host display. Interval zero disables
both native VSync and this limit. The host environment variable
`BOXEDWINE_EGL_VSYNC_FPS` overrides the limit (1â€“1000), or `0` uses only the host's
VSync. The physical monitor mode and the reported XRandR refresh rate are unchanged.
This pacing applies to native EGL windows; browser presentation is unchanged.

Set host `BOXEDWINE_EGL_SWAP_LOG=1` to log measured FPS every two seconds.
For a timing regression on a 60 Hz host, set host `BOXEDWINE_EGL_VSYNC_FPS=20`
and add guest `-env EGL_TEST_VSYNC_FPS=20` to the command above. The lower limit
lets the test distinguish VSync on from off even when the desktop compositor
limits unsynchronized swaps. Run timing tests without other heavy workloads.

## Browser cleanup and library selection

The runner also requires the standalone wineserver-cleanup marker and then
observes the browser for fifteen seconds. A passing assertion or a targeted
pthread skip cannot bypass cleanup; a timeout or browser error during that
observation fails the run. `--cleanup-wait-seconds` changes the positive
observation duration. Keep it at least fifteen seconds for branch acceptance.
After Chrome exits, the launcher audits its full log and rejects unexpected GL
diagnostics, uncaught exceptions and GPU process failures. The manifest stores
each diagnostic with its log line. The only permitted messages are bounded
negative API probes: three buffer-boundary errors, one invalid compressed
upload (two when S3TC is unavailable), and the forced context-loss notification.
These allowances require the corresponding test's PASS marker and never permit
other errors, additional occurrences, or failed cleanup. Missing or empty logs
also fail. An independent artifact audit remains part of branch acceptance.

`runEGLBrowserTest.py` now uses the shared isolated-browser backend. It requires
the probe's exact pass line, a successful Linux process exit, fifteen seconds
of observation, and a clean audit of the complete final Chrome stderr. It
retains redirected output, browser errors, the launch URL, input hashes and
the Chrome profile. The reported single check represents the complete EGL
executable; it is not a Wine assertion count. No Wine process is launched.

Use `--build-dir` and `--executable` to select frozen inputs. With
`--use-filesystem-libraries`, the app ZIP contains only the probe and clears
`LD_LIBRARY_PATH`, so the root supplies GL/EGL/GLES. Without that option, the
runner packages the three libraries in `lib` beside the executable; use
`--library-dir` to select another bundle. The options are mutually exclusive.
The selected source and bundled-library hashes appear in `egl-audit.json`.


## RGB565 readback control

Run the production readback helpers in an isolated Chrome WebGL2 context:

```sh
node tools/testing/opengl/runRGB565ReadbackTest.mjs CHROME PLAYWRIGHT_MODULE OUTPUT
```

This checks all 65,536 RGB565 colors against direct `readPixels`, with both
ordinary and shared heaps and both client-memory and temporary-buffer paths.
It also checks pack skips/padding, restored GL state, invalid reads, multisample
fallback, and the direct path for RGB10_A2. The target backend must expose
RGB565 as its preferred read format, as Chrome/ANGLE D3D11 does.
An optional fourth argument selects an older `glcommon.cpp` as a failing
control. Results and 640x480/1280x720 readback timings are written to
`OUTPUT/readpixels-result.json`. Run without concurrent graphics workloads;
these are helper timings, not full Wine/game frame-rate measurements.

## Fullscreen compositor control

The standalone fullscreen layer control runs with:

```sh
node project/emscripten/testCanvasFullscreen.mjs
node tools/testing/opengl/runCanvasFullscreenTest.mjs CHROME PLAYWRIGHT_MODULE NEW_OUTPUT
python tools/testing/opengl/auditCanvasFullscreenTest.py NEW_OUTPUT --output NEW_AUDIT.json
```

The Chrome control uses the production HTML's canvas order and checks the
bare `canvas` selector used by Emscripten's fullscreen sizing. It retains original-target and fixed-target compositor
screenshots, switches between the two canvas layers, checks keyboard input
and actual pointer lock, then exits fullscreen. It needs an isolated browser
and no concurrent graphics workload. Its scene uses two diagnostic 2D canvases;
it is a browser layer/input test, not an OpenGL or game rendering oracle.
The separate auditor requires all nine checkpoints, verifies retained source
and image hashes, checks 81 compositor pixels against the fixture colors and
audits the complete Chrome log. It needs Pillow from
`tools/testing/wine/requirements-frames.txt`. The browser driver alone establishes
DOM/input behavior; the pixel audit is required to establish visible layering.


## Threaded WebGL frame lifetime

Run the production presentation and worker scheduling helpers in isolated
Chrome workers with real WebGL1/WebGL2 contexts:

```sh
node tools/testing/opengl/runThreadWebGLPresentationTest.mjs CHROME PLAYWRIGHT_MODULE OUTPUT
```

This checks frame orientation, requested/viewport cropping, GL and pixel-pack
state, and the one-frame-in-flight limit. A 300-frame stress run yields through
the production worker message channel between frames, then captures Chrome's
GPU memory dump. At most 16 frame-sized shared images may remain. The overall
dump can report failure because the worker is deliberately blocked during the
capture; a valid GPU-process dump is still required.

Set `BW_PRESENT_BLOCKED=1` for the failing control: frames are presented without
returning to the worker event loop, reproducing the old MT dispatch loop's
retained images. Results and the trace are saved as `report.json` and
`memory-trace.json` in OUTPUT. This isolates presentation lifetime; also run a
full game and normal guest shutdown to exercise the C++ dispatcher and pthread
cleanup.

The MT dispatcher consumes a separate frame-yield request from `glSwapBuffers`;
it does not clear the CPU's existing `yield` flag. That flag also controls Wasm
JIT dispatch, so resetting it changes more than GPU frame lifetime. Keep score
comparisons free of worker debugger attachment, memory tracing and concurrent
graphics workloads; collect memory evidence after the scored game tests.
