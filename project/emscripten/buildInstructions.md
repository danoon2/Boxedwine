# Emscripten Build

The four browser targets are `release`, `jit`, `multiThreaded`, and
`multiThreadedJit`. Each target retains its own object directory.

Compilation and linking both default to `-O2`; override them together with
`OPTIMIZATION_FLAGS` when comparing builds. Both ST modes check their
one-millisecond scheduler deadline after batches of at least 1,024 instructions,
while honoring explicit yields after every dispatch. ST JIT also retains its
existing instruction budget within each dispatch.

All four browser targets and their automation variants start with 512 MiB of
Wasm memory and allow growth up to 3 GiB. They share `RUNTIME_MEMORY_FLAGS` in
the makefile; memory is grown on demand.

The configuration dependency records compiler paths/versions, make flags,
`EMCC_CFLAGS`, and `SOURCE_DATE_EPOCH`. Changing or removing either environment
setting recompiles and relinks; unchanged settings preserve the existing
objects and outputs. Keep a fixed `SOURCE_DATE_EPOCH` when comparing cold and
incremental builds, since the executable embeds `__DATE__` and `__TIME__`.

## Browser Requirements

Filesystem v39's Wine exception patch requires the matching Boxedwine CPU
exception fixes. Rebuild and deploy the browser engine when adopting v39 so
integer overflow, instruction addresses, and signal context flags agree with
Wine's exception handling.

Filesystem v27's extended software vertex constants require a web engine that
advertises `GL_ARB_uniform_buffer_object`. Uniform buffers are core WebGL 2
features, but Wine needs that capability name because Boxedwine reports a
desktop-style OpenGL 3.0 version. Rebuild and deploy all browser modes from this
branch when adopting v27; replacing the filesystem ZIP alone does not update
an already deployed engine.

All targets use native Wasm exception handling in the standardized (exnref)
encoding (`WASM_EXCEPTIONS_FLAG` in the makefile). Browsers need exnref
support: Chrome/Edge 137+, Firefox 131+, or Safari 18.4+. Older browsers fail
to compile the module. To build for them with Emscripten's legacy exception
encoding instead:

```sh
make release WASM_EXCEPTIONS_FLAG=-fwasm-exceptions
```


## Build

From `project/emscripten`:

type make and the name of the target. See contents of ./Build/<Target> folder for output

## Package the offline web demo

Run the following from `project/emscripten` in a clean checkout with the
Emscripten SDK active, Python 3.10+ and Go 1.24+ on Linux or macOS.
For local builds, use the same checkout for the engine and packaging.
The packager reads the version, Pinball settings and filesystem manifest
from the engine commit. It checks both data ZIPs against their SHA-256
hashes and never publishes or fetches assets.

```sh
set -e
export SOURCE_DATE_EPOCH="$(git show -s --format=%ct HEAD)"
for target in jit multiThreadedJit release multiThreaded; do
    make "$target"
done
sh web-release/runner/build.sh ../../tmp/web-release/launchers
python3 web-release/package.py \
    --launchers ../../tmp/web-release/launchers \
    --emscripten-license "$EMSDK/upstream/emscripten/LICENSE" \
    --filesystem /path/to/TinyCore15Wine11.0-web.zip \
    --pinball ../linux/Deploy/LocalBuildSite/demos/apps/pinball.zip
```

The ZIP lands under `tmp/web-release/dist` in the repository. Use
`--build DIR` to package a separate Emscripten `Build` tree. The four
directories Jit, MultiThreadedJit, Release and MultiThreaded become
`st-jit`, `mt-jit`, `st` and `mt` respectively. Only the six player files
from each build are copied. Game data and the Wine ZIP live in `www/data`.

To package a published Jenkins build, skip the four `make` commands and add
`--jenkins-build /path/to/build-directory` to the packaging command. Place
the build site's `build.json` and the corresponding `build-N.zip` together
in that directory. For example, 26R2 build 28 uses `build.json` and
`build-28.zip` from `branches/release__26R2/builds/28/` and its `artifacts/`
subdirectory. The commit in the metadata must be available in local Git.
The packager copies all four players from the archive. If Jenkins omitted
`fsfs.js`, the packager supplies it from the recorded commit.

Extract the ZIP to a new folder and start the launcher for your platform.
Use `-no-browser -port 0` for automated checks. Confirm all four links start
Pinball, click inside the table, press F2 and hold and release Space.
Check `window.crossOriginIsolated` and `Module.boxedwineAudio.snapshot()`
on the running player. The guide in `www/guide.html` includes the same
Apache directives as the packaged `.htaccess`.

## Package the Jenkins Web folder

Jenkins runs `bash ../../tools/jenkins/package-web.sh` from
`project/emscripten` after compiling all four players. For a local test,
use a clean `Deploy/Web` destination and set `BUILD_NUMBER`. The script
uses the active Emscripten SDK and builds standalone launchers with Go.
See [Jenkins packaging](../../tools/jenkins/instructions.md#web-package-in-the-jenkins-build)
for cache and toolchain details.

The script passes `--jenkins-output Deploy/Web` to the same packager.
The build ZIP contains the demo, launchers and guide under `Web/`.
The first launch fetches the exact numbered web filesystem from the
engine commit's manifest. The launcher checks its size and SHA-256
before saving it in `Web/www/data/`. All four players reuse that ZIP.
For manual installation, follow the link and destination in `Web/README.txt`.


## Running Single Threaded Build
- runs in main browser thread

python3 -m http.server <port number>

Browser input regression checks (no build required):

```text
node testBrowserMouseCoordinates.mjs
node testBrowserMouseButtons.mjs
node testBrowserKeyboard.mjs
```

To check the single-threaded browser keyboard path in Fire Fight, hold Left
and Up, then hold Ctrl to fire. Release Left while firing. The ship should
stop turning and keep accelerating. Release Up before Ctrl and check that
the ship slows down without another key press. Also try pressing Ctrl first.

Browser mouse movement and buttons use Boxedwine's own DOM handlers in both
absolute and pointer-lock modes. SDL's Emscripten backend unregisters its canvas
callbacks when a temporary OpenGL window is destroyed, so captured input must
not depend on those callbacks. Locked movement updates the same virtual cursor
as guest warps and polling; CSS-scaled fractional movement is retained.

For an end-to-end regression check, start the System Shock 2 demo, enable mouse
capture, and use its menus. Enter training, then verify horizontal and vertical
mouse-look, release/reacquire capture, and click through the pause menu. Test
after the transition to 3D: working menus alone do not cover the GL window
destruction that previously broke captured input.

For a startup check, launch Motorhead from the Demos page. The player removes
its loading screen when it sees `Showing Window` on a line by itself. In
Troubleshooting, check that Wine's cursor control sequence (`ESC[?25h`) does
not share the first marker's line. The intro should appear with about 20
seconds left. Press Enter to start a race, then restart and let the countdown
expire to check that the noninteractive demo still starts.


## Running Multi-Threaded Build
- runs using Emscripten -pthread -sPROXY_TO_PTHREAD=1

browser cross-origin isolation headers required for `SharedArrayBuffer`

node server.mjs <port number>

alternatively make sure your web server returns COEP, COOP headers

### X11 redraw regression check

Launch MDK Perf from the demo catalogue in both multi-threaded modes, using
the GDI DirectDraw renderer, `bpp=8`, and `resolution=640x480`. Use the Wine 11
v22 or newer filesystem; v21 does not exercise the direct paletted drawing
path. Leave the mouse still for at least 15 seconds. The "This Machine" graph
and score must continue updating, including before the first mouse movement.
Move the mouse, stop again, and check that updates continue. The bars should
retain their green palette. This catches dirty X11 windows being presented
only when Wine flushes its display while processing input.

Launch Halo Trial in multi-threaded JIT mode with fresh memory storage. Its
"Halo - Warning" startup dialog must appear without mouse input, and clicking
"Continue Anyway" must reach the animated main menu. This catches a hidden
window retaining dirty pixels after a presentation and then failing to request
another presentation when mapped.

## Browser audio

All four targets use an AudioWorklet output backend when AudioWorklet and
SharedArrayBuffer are available. Serve over HTTPS or localhost with the COOP
and COEP headers above, including for single-threaded builds. Otherwise audio
falls back to SDL. Append `&audioBackend=sdl` to a demo URL for an A/B comparison.
Worklet initialization failures also fall back to SDL on the next audio write.

The worklet uses a separate shared PCM ring, so single-threaded Wasm memory
does not need to become shared. The guest queue has a fixed 30 ms target,
rounded to whole PCM frames and at least two fragments. Its capacity and
fragment size depend only on the negotiated PCM format and stay fixed during
playback, including if that voice falls back to SDL. Live resizing is unsafe:
Wine infers queued PCM from cached capacity, and GETOPTR counts block changes
using the fragment size. Underrun telemetry never changes either value.
Startup/recovery collects up to 20 ms of real PCM, with a 20 ms timeout for short
packets. SDL converts PCM formats without resampling; the worklet's
32-tap windowed-sinc converter carries its fractional phase and history between
callbacks. It needs 16 input frames of lookahead (1.45 ms at 11025 Hz), instead
of SDL's 512-frame resampler staging. Empty output is silenced without inserting
silence ahead of future writes. Closing drains the converter tail; reopening
starts a new ring. After 20 ms without new PCM, a short final packet is padded
at the filter edge so WaveOut can observe completion before closing the device.
Before user activation, a silent drain lets Wine progress.

Inspect `Module.boxedwineAudio.snapshot()` in the browser console for the
actual render quantum, input/output rates, negotiated target/current/maximum queued duration,
consumed frames, nonzero output samples, queue failures, and starvation counts.
Starvation includes intentional gaps in apps that stop supplying PCM; compare
counter deltas during continuous playback, not just their lifetime totals.
`baseLatencyMs` and `outputLatencyMs` are browser/device estimates, not an
end-to-end input-to-speaker measurement. The queue limit includes the worklet's
lookahead but excludes browser/device output latency.

The worklet source is embedded in the generated JavaScript and loaded from a
Blob URL; it adds no deployment asset. Sites with a restrictive CSP must allow
the worklet module or will use the SDL fallback. Main-thread marshaling remains
necessary for pthread producers; one status query returns queue occupancy or
failure. Fragment/capacity calculations require no round trips to JavaScript.
The worklet never calls or blocks on Wasm.

Run the deterministic PCM, resampling, lifetime, and fallback checks with:

```text
node --test testAudioWorklet.mjs
```

For an end-to-end Wine check, compile
`tools/testing/wine/tests/waveout_stream_probe.c` with MinGW (`-lwinmm -lm`), ZIP
the executable, and launch it as a demo. It plays 8-bit mono, 16-bit stereo,
and float stereo streams and reopens the output between them. Click the canvas
during its startup pause to enable Boxedwine sound. Add `audioFreq=22050` so
both requested sample rates are available, and run with both
`sound=true` and `sound=false`; `C:\audio-output-probe.log` must end in
`AUDIO_RESULT PASS`. This checks stream completion, not acoustic latency.
For sustained-tone testing, compile with `-DAUDIO_PROBE_BLOCK_MS=5000
-DAUDIO_PROBE_CYCLES=1`; each format then plays continuously for 20 seconds.

## MT JIT memory ordering

MT JIT omits the extra full guest-memory instruction fences by default on all
hosts. Use `-safe-memory` before the guest program to enable them, or append
`&safe-memory=true` to a demo URL. This applies on x64 too: there is no browser
or CPU detection. The option affects MT Wasm JIT execution, including its
interpreter warmup and fallback; native and single-threaded execution are
unchanged. Locked operations keep their existing atomic implementation.

The default favors performance and does not guarantee x86 ordering for ordinary
shared-memory accesses under the Wasm memory model. ARM64 has reproduced an
intermittent locked-CMPXCHG/plain-store unit-test failure without these fences.
Use `-safe-memory` for applications that need this ordering. Builds with `__TEST`
defined enable it by default, so both CI and manual unit-test runs retain the
fences on every host without an extra argument. A compiler barrier remains in
interpreter fallback even when the extra hardware fences are disabled.

The mode is fixed at startup before guest execution and shared by every pthread.
The startup log reports `WASM JIT MT safe-memory: on` or `off`. Recorded modules
use the selected mode. MT block hashes include an ordering revision and mode,
so fenced and unfenced caches cannot be reused across modes; a mismatch
recompiles the block. Older MT cache identities are invalidated, while ST cache
identities are unchanged.

Run `node testWasmMemoryOrdering.mjs` to check browser option handling. The unit
test runner also accepts `-safe-memory`, although it is already on by default.

## WASM JIT cache compatibility

The current cache version is `v6`. Record new cache ZIPs with this build;
`v5` modules embed an older CPU layout and are rejected. Keep the cache version
in `boxedwine-shell.js`, `jitWasmCodeGen.cpp`, and the offline cache pipeline
in sync whenever generated modules become incompatible with the runtime.

Run `node testJitCacheVersion.mjs` to check old-cache rejection, current-cache
imports in ST/MT loaders, and flat-to-grouped pipeline round trips. The test
uses `binaryen_js.js` from this directory, or accepts its path as an argument.

## Reusing offline optimizer output

The offline pipeline can retain Binaryen's per-module output between runs:

```text
node boxedwine-wasm-jit-cache-pipeline.mjs --optimizer-cache-dir ../../tmp/jit-optimizer-cache input.zip output.zip
```

This cache is separate from the guest JIT cache version and runtime compatibility
checks. Both flat and grouped pipelines can reuse it. Keys include the input WASM
bytes, optimizer JS and assets requested through `locateFile`, pipeline/cache
implementation, pass order and settings, and Node version. Use a self-contained
Binaryen bundle such as the supplied `binaryen_js.js`; arbitrary wrapper modules
with additional imports are not covered by this dependency tracking.

Each entry stores a hash of its output. Damaged entries are recomputed; writes
publish a complete record atomically. The cache reports hits, misses, and invalid
entries. Omit `--optimizer-cache-dir` for an uncached control. The pipeline also
reports optimizer loading/identity time and per-module optimization/cache time
as `OPTIMIZER_TIMING` records. These are offline build timings, not game frame times.
ZIP manifests still contain generation timestamps, so compare WASM payloads and
manifest content excluding `generatedAt` when validating cached output.

Lightweight cache and integration checks use a fake optimizer:

```text
node testOptimizerCache.mjs
node testOptimizerPipeline.mjs
```

Validate the actual bundled optimizer separately from browser/compiler work:

```text
node validateOptimizerCache.mjs ../../tmp/optimizer-validation
```

The output directory must be new. An optional second argument selects a
self-contained Binaryen bundle. The validator keeps every input, log, output
and timing sample. It checks cold misses and warm hits, compares flat/grouped
WASM and manifests (excluding generation timestamps), and executes all 64
synthetic memory-reading exports after each of eleven pipeline runs. The
uncached control must change the input bytes, so a no-op optimizer cannot pass.

## Separating linker and optimizer build time

Emscripten's `EMPROFILE=1` writes structured profiling events under
`$TMPDIR/emscripten_toolchain_profiler_logs`. Use a new temporary directory
for each compile/link phase, retain the command's actual exit code and logs,
and summarize the completed trace:

```text
python3 summarizeBuildProfile.py /path/to/phase-temp/emscripten_toolchain_profiler_logs --build-exit-code 0 --output new-profile-report.json
```

Replace the example zero with the observed exit code. The report fails for
failed builds, malformed or incomplete traces, clock reversals and duplicate
process records. It preserves source hashes and refuses to overwrite a report.
Emscripten may leave a process status unrecorded at normal `atexit`; the
separately captured build status remains required.

The `link`, `binaryen` and nested `wasm_opt` blocks distinguish linker work
from WebAssembly optimization. Timings are inclusive: do not add `wasm_opt`
to its `binaryen` parent. `busy_seconds` merges overlapping intervals across
compiler processes; `process_seconds` sums durations and may exceed wall time.
Neither measures CPU self time. Retain the outer phase's wall-clock measurement
to include work outside the profiled blocks. Profiling can perturb build time;
compare emitted output hashes with the ordinary build before reusing its
runtime validation.

On POSIX, Emscripten's compile-only path uses `os.execvp` to replace Python
with Clang. Its profiler atexit handler and enclosing block exits never run,
so those compiler traces are unfinished even when compilation succeeds.

`profileCompiler.py` is an optional adapter for that POSIX exec path. It waits
for the compiler subprocess, allowing Emscripten's profiling blocks and atexit
handler to finish. It requires `EMPROFILE=1`, preserves compiler arguments,
standard streams and ordinary exit codes, and reports a signal as `128 + signal`.
Use it only for diagnostics; waiting in an extra Python wrapper adds overhead.
For example, with isolated output directories and explicit installed SDK paths:

```sh
profile_dir="$(mktemp -d)"
printf 'release: export BUILD_DIR := %s\nrelease: export ASSET_FILES := boxedwine-shell.js boxedwine.css\n' \
  "$profile_dir/build" > "$profile_dir/isolate.mk"
EMPROFILE=1 TMPDIR="$profile_dir" make -f makefile -f "$profile_dir/isolate.mk" release \
  CC='python3 /path/to/project/emscripten/profileCompiler.py /path/to/emscripten/emcc.py' \
  CXX='python3 /path/to/project/emscripten/profileCompiler.py /path/to/emscripten/em++.py'
```

## Profiling the WASM JIT

Build a clean checkout with `make multiThreadedJit WASM_PROFILING=1`
(or `make jit WASM_PROFILING=1`). Keep the usual optimization flags. This
preserves Emscripten function names and adds names to generated guest blocks,
including functions remapped into runtime module groups. Switching this option
rebuilds objects through the makefile's compiler/configuration dependencies.

Generated names contain the guest process, mapped file basename, file offset,
linear x86 instruction address, and block instruction count. An unmapped block
is labeled `Unknown`; its file offset is not meaningful. The file offset is
not a PE RVA. Names add metadata bytes and can affect module batching, so use
this build to locate hotspots and validate speed changes with a normal build.

Capture short samples during sustained rendering in Chrome's Performance
panel, with CPU sampling enabled and no CPU throttling. Include pthread worker
tracks. Profile startup separately, and measure benchmark scores with DevTools
closed. The optional `BOXEDWINE_WASM_JIT_PROFILE` timing/counter instrumentation
is independent and is not enabled by `WASM_PROFILING=1`.

For logging-based diagnosis without a debugger connection, use another clean
checkout and build with:

```
make multiThreadedJit WASM_PROFILING=1 'GCC_EXTRA_FLAGS=-DBOXEDWINE_WASM_JIT_PROFILE -DBOXEDWINE_WASM_JIT_NAMES'
```

The counter macro changes `CPU` layout, so every object must be rebuilt. It
logs cumulative `[WASM JIT profile]` records about every five seconds. Compare
deltas between records from the same phase of the workload. Most helper counts
and timings are estimates from one-in-1024 sampling. Timings include nested
calls, clock overhead and worker descheduling; they are not additive CPU
self-time percentages. Some chaining fields apply only to the single-threaded
dispatcher, and `instantiate` does not cover deferred MT group installation.
Use counter builds to narrow a hypothesis, then confirm it with a short worker
CPU profile and a normal build benchmark.

Before interpreting a render profile, check
`Module.getWasmJitMtRuntimeBatchStats()` in the browser console. Installation
failures can leave hot blocks interpreted and distort the apparent balance
between guest code and emulator helpers. Worker installation errors are
forwarded through Emscripten's `printErr` handler.

For a focused regression check of heap addresses above 2 GiB, run
`node testJitHighMemory.mjs Build/MultiThreadedJit/boxedwine.js` after building
the non-test MT JIT target. This executes the emitted production group
installer with real WASM modules and memory, stubbing broker bookkeeping.
It checks compilation, table reservation, output slots, and execution with
both low and high addresses. The test reserves just over 2 GiB of shared
linear address space but touches only a few pages.

Run `node testWebGLHighMemory.mjs` to check the WebGL buffer readback helper
with low and high addresses before and after memory growth, using both shared
and unshared memory. Pass a compiled runtime path, for example
`node testWebGLHighMemory.mjs Build/Release/boxedwine.js`, to check the emitted
helper instead. The test uses a stub WebGL context to verify the destination
offset and copied bytes; it does not require a browser or GPU.


## Extracting browser demo archives

Add `extract=1` to the launcher URL to unpack every member of the `app` and
`overlay` ZIPs before starting Wine. Empty directories are preserved, nested
ZIPs remain files, and the compressed demo archives are not kept mounted.
The separate `root` Wine filesystem ZIP and CD-ROM images are unaffected.
Without this option, demos keep their existing compressed ZIP mounts.

Existing files are kept so saved games and settings survive. With persistent
storage, only changed files and deletion records are saved; unchanged extracted
files are supplied again by the archive on each visit, as with ZIP mounts.
Earlier overlays retain priority over later ones. Extraction uses more memory
for application data but avoids repeated decompression during random file
reads. Invalid archives stop startup and report an error.

Run the launcher regression tests with:

```bash
node --test project/emscripten/boxedwine-shell.test.cjs
```

## Hosting CD-ROM media

CD-ROM images can be hosted separately from the runtime with
`cdrom=e:LessonDisc.iso&cdromBase=../../../../apps/`. `cdromBase` accepts the
same base URL format as `appBase` and `overlayBase`; without it, disc files
are resolved beside the runner page.

## Running The Multi-Threaded OpenGL Bootstrap Regression

This browser-only target verifies that supported WebGL procedures are
available after SDL creates the window but before Wine creates its first GL
context:

```bash
make testMultiThreadedOpenGL
node server.mjs --root Build/TestMultiThreadedOpenGL --port 8001
```

Then open:

```text
http://127.0.0.1:8001/boxedwine.html?0&1&1
```

The one-test run must report `0 tests FAILED`.


