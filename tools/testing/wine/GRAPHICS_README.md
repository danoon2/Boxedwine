# Wine graphics tests in Emscripten and native Wine

`runWineTests.py` is the unified Wine test entry point and accepted-result
policy. Its `wineGraphicsBrowser.py` backend runs DirectDraw, D3D8, D3D9,
D3DX9 and D3DXOF groups in an isolated Chrome profile with in-memory storage.
Select the runtime mode and inputs explicitly; the CLI defaults retain the
earlier published baseline and single-threaded non-JIT build.

The [current filesystem manifest](../../buildWine/webgl_filesystems.json) selects
the release and its graphics source series. Release changes are recorded in the
[filesystem changelog](../../buildWine/changes_wine11_web.txt). The frozen full-suite
qualifications below retain their original input hashes; they do not qualify a
new filesystem automatically.

The latest full graphics qualification uses [the v39 patch manifest](webgl-test-divergences-v39.json)
and [reviewed v39 counts](graphics-baseline-v39-candidate.json). Its SSE DLLs
pass all 56 ST JIT / MT JIT groups with the original v38 test executables. The
previous quaternion failure is resolved; assertion, TODO and skip counts are
unchanged. See the [qualification record](graphics-sse-build-20260914.json)
and [BUILD_TESTS.md](BUILD_TESTS.md). Match the archive and filesystem to the
baseline hashes; a matching filename is insufficient.
Use ST JIT and MT JIT for focused development runs.

The [September 15 v40 upload](graphics-performance-package-20260915.json) added
three performance patches and retained the same Wine test policy. Its exact
DLLs passed 5,132 targeted depth/stencil checks; the full v39 matrix above has
not been rerun against v40.

The September 19 v41 upload (`webgl_filesystems_v11.json` in Git history) adds the
indexed-draw and DirectDraw RGB10 corrections from the branch review. The
[validation record](graphics-review-fixes-20260919.json) identifies its
7,156 passing browser checks across all four runtime modes, before/after
controls, and verification that the hosted ZIP matches the tested candidate.
The full v39 graphics matrix has not been rerun against v41.

## Device-reset lighting regression

[`d3d9_light_reset_probe.c`](tests/d3d9_light_reset_probe.c) fills all active light
slots, resets the device, and renders newly defined, disabled and re-enabled
lights. Five cycles check 25 pixels against fixed expected colors. The probe
uses an invisible, non-activating window and no game files. Build its x86 EXE
from a Visual Studio x86 tools prompt with:

```bat
cl /O2 /MT d3d9_light_reset_probe.c d3d9.lib user32.lib
```

Windows passes all 25 checks. Wine 11 stateblock cleanup freed the light tree
without clearing its active-slot pointers, preventing new lights from acquiring
slots after Reset and allowing reads from freed light objects. The
[shared Wine fix](../../buildWine/patches/wine11_wined3d_reset_lights.patch)
clears those slots, matching the existing command-stream state cleanup.
[Source series v62](webgl-test-divergences-v62.json) also applies it to WebGL.
It adds no application-specific behavior or graphics-test exceptions.

Focused comparison runs reproduce 14 failures without the fix and pass all
25 checks with it on native Win32/Win64 and ST, MT, JIT and MT JIT on Linux x64,
Linux ARM64 and Mac ARM64. These component tests do not qualify a packaged
filesystem or establish the cause of every application rendering failure.

## DirectDraw vertex-buffer lifetime regression

Links 2003 Quick Start faults at `LinksMMIII.exe + 0x66c4c` after loading
Skeleton Coast to 100%. The game writes diffuse colors through a retained
vertex-buffer Lock pointer after Unlock and DrawIndexedPrimitiveVB. WebGL's
static-buffer upload evicts the unlocked CPU shadow, invalidating that pointer.
The original CPU-only workaround also made all such writes visible on the next
draw. Native comparisons below distinguish pointer lifetime from GPU coherence.

The historical [v56 source series](webgl-test-divergences-v56.json) selected
[`webgl-ddraw-vertex-buffer-sysmem-against-wine-11.0.patch`](../../d3dToWebGL/webgl-ddraw-vertex-buffer-sysmem-against-wine-11.0.patch).
It uses DirectDraw's existing CPU vertex-buffer path when WebGL is enabled;
each draw uploads current data. Reported application caps and non-WebGL buffer
selection were unchanged. It shipped in revision 43 full and web archives,
and is superseded by source series v63 in filesystem revision 56. Fresh versioned and latest-alias
downloads matched the tested archives and passed profile validation.

The CPU allocation remains owned by the WineD3D buffer and is freed through the
normal resource cleanup after the final Release. Draws reuse the device's
streaming buffers, which are freed with the device. The change adds no reference
or permanent cache; it retains CPU storage while the application owns the buffer.
The checks below cover rendering and the crash, not sustained memory usage.

Build the focused probe in WSL:

```sh
i686-w64-mingw32-gcc -O2 -Wall -Wextra \
  tools/testing/wine/tests/ddraw_vertex_buffer_lifetime_probe.c \
  -o tmp/links2003-quickstart/DDrawVertexBufferLifetimeProbe.exe -lddraw -ldxguid
```

Run with a Windows Python installation and an existing candidate filesystem:

```powershell
python tools/testing/wine/runGraphicsProbe.py `
  --probe vertex-buffer-lifetime --lifetime-matrix `
  --executable tmp/links2003-quickstart/DDrawVertexBufferLifetimeProbe.exe `
  --filesystem tmp/filesystem-v56-release/TinyCore15Wine11.0-web.zip `
  --build-dir project/emscripten/Deploy/Web/SingleThreadedJit `
  --mode single-threaded-jit --headless `
  --output tmp/links2003-quickstart/lifetime-rerun
```

Use a new output directory for each run. The probe checks reported caps and
size, then red, green and blue pixels across initial upload, retained-pointer
writes and a normal relock, for both requested video-memory and system-memory
buffers. The current default must report six draws, 72 checks, zero failures and exit status 0.
The v42 control faults on the first retained-pointer write after 26 checks.
The candidate passed in ST JIT and MT JIT; Wine's `ddraw` groups `d3d` (2,499
checks, 11 TODOs) and `visual` (279 checks, one TODO) also passed in ST JIT with
unchanged counts and no skips. Local artifacts and exact input hashes are in
`tmp/links2003-quickstart/final-*` and `validation-*.json`.

The final revision 43 web ZIP passed the 71-check probe in all four browser
modes. Its ST JIT and MT JIT runs also passed `ddraw` `d3d`, `visual` and
`refcount` (96 checks, 10 TODOs); the full ZIP passed all four groups in ST JIT.
There were no failures or skips, with the same expected TODO counts. Exact
archive, runtime and test identities are in
`tmp/filesystem-v43-release/browser-results.json`.

The regular Wine OpenGL path exhibited the same retained-pointer fault on
Boxedwine Win32 and x64, after 26 checks. Filesystem revision 49 applies
[`wine11_ddraw_vertexbuffer_lifetime.patch`](../../buildWine/patches/wine11_ddraw_vertexbuffer_lifetime.patch)
to both regular Wine variants. It uses the existing CPU vertex-buffer path for
D3D7 as well as earlier interfaces. The separate WebGL DLLs are unchanged.
Both packaged variants pass all 71 lifetime checks and 189 screen-extents checks
on Win32 and x64. The regular DirectDraw `d3d`, `visual`, and `refcount` groups
also retain the same counts and TODOs as revision 48 on Win32, with no failures
or skips. Inputs and results are retained in `tmp/filesystem-v49-release`.

The earlier host-Windows baseline faulted because the probe enabled clipping
while declaring `D3DVBCAPS_DONOTCLIP`. The current probe disables clipping,
matching its buffer caps. It now passes on native Windows, including retained
pointer writes for XYZRHW buffers on both HAL and T&L devices.

The current regular-Wine and [WebGL v63](webgl-test-divergences-v63.json) patches distinguish hardware rasterization
from hardware vertex processing. Ordinary HAL VB draws read current CPU data;
the T&L HAL retains GPU buffers and draws for untransformed video-memory VBs.
XYZRHW (pretransformed) buffers use CPU storage on either device. WineD3D managed
storage retains a CPU shadow for GPU buffers, preventing their lock allocation
from being evicted after upload. This retains extra CPU memory, but hardware
buffers still use GPU storage and do not upload on every draw. Explicit
SYSTEMMEMORY and pre-D3D7 buffers retain their previous routing, as does the
CPU path needed by untransformed screen-extents queries. Filesystem revision 56
ships both implementations. Its final full/web ZIPs each pass the 48-case,
288-draw, 3,641-check matrix on Win32/x64 and ST, JIT, MT and MT JIT browsers,
with no TODOs, failures or skips. Native traces show 240 CPU-forwarded draws and
48 GPU draws per matrix. Exact inputs and logs are retained in
`tmp/filesystem-v56-release`. The earlier all-CPU control fails the hardware
indexed-caching checks; unpatched Wine faults on retained-pointer writes.

The native comparison distinguishes storage behavior from a supported API
contract. With XYZ or legacy D3DFVF_LVERTEX video-memory buffers on a T&L
device with DrawIndexedPrimitiveVB, retained writes leave the triangle red; a proper relock
updates it to blue. On the ordinary HAL, both layouts consume retained writes.
With XYZRHW or explicit SYSTEMMEMORY, retained writes are visible as green
on both devices. The probe's
`--observe-retained` option reports that result without requiring undefined
writes to be coherent. NVIDIA's [DX7 vertex-buffer guide, pages 5–6](https://developer.download.nvidia.cn/assets/gamedev/docs/VBs.pdf)
describes AGP storage that both CPU and GPU can access, but explicitly limits
the returned pointer's validity to the lock. Its [GeForce 256 guide](https://developer.download.nvidia.com/assets/gamedev/docs/GeForce_Optimization2.pdf)
also distinguishes pretransformed vertices from hardware transform and lighting.
These are allocation and device distinctions, not evidence for a Win9x-only
rule. The native comparison here runs on Windows 11; no Windows 9x VM result
has been assumed.

Read-only disassembly of the original Links executable identifies the affected
buffer as `D3DFVF_LVERTEX` (`0x1e2`, 32-byte stride, diffuse color at offset 16).
It uses a normal WRITEONLY lock, not DISCARD. Restricting the fix to XYZRHW
alone would miss that buffer. Its T&L device selection enables nominal
video-memory allocations; its software-processing selection uses SYSTEMMEMORY.
The T&L indexed draw must keep its uploaded copy while retaining writable lock
storage. The ordinary HAL submission path instead consumes current CPU data.
The native driver also consumes retained writes for nonindexed T&L draws; that
undocumented coherence is recorded without forcing those draws through CPU
submission. The API requires a fresh Lock before writing on every device.

Run these combinations on native Windows and the candidate regular Wine:

```text
probe.exe
probe.exe --tnl
probe.exe --discard --draw-primitive
probe.exe --tnl --discard --draw-primitive
probe.exe --xyz
probe.exe --lvertex
probe.exe --lvertex --draw-primitive
probe.exe --lvertex --discard --legal-only
probe.exe --tnl --xyz --legal-only
probe.exe --tnl --lvertex --legal-only
probe.exe --tnl --lvertex --expect-stale
probe.exe --tnl --xyz --discard --draw-primitive --legal-only
probe.exe --matrix
```

Cover both draw methods and discard settings for each device/format pair.
The matrix runs 48 combinations / 288 draws, covering legal relocks and retained
writes with both lock modes and draw APIs. Indexed T&L retained-write cases
require the old uploaded color; nonindexed T&L cases only record that undefined
coherence and verify pointer access and the subsequent legal relock. All other
cases require current colors. All DISCARD relocks rewrite positions as well as
colors. Use `WINEDEBUG=+ddraw` to verify that the matrix forwards 240 draws through
CPU submission and keeps 48 untransformed video-memory draws on the T&L GPU
path. Explicit SYSTEMMEMORY and ordinary HAL draws must forward. Redirect guest
stdout and stderr separately so Wine console escape sequences and trace output
cannot corrupt the numeric summary.

The component comparison passes 3,641 checks / 288 draws on native Windows 11 (NVIDIA
RTX 4070 SUPER), Boxedwine x64, and Boxedwine Win32. The candidate Wine 11.0
OpenGL DLL is built from the source patch above; traces confirm the 240 CPU /
48 GPU draw split. These component results supplement the packaged revision 56
checks above; gameplay qualification is recorded separately. Local results are retained in
`tmp/branch-review/native-matrix-final.log` and `single-matrix-{x64,win32}.json`.

## Run a Wine graphics group

For example, with a frozen ST JIT runtime and matching Wine inputs:

```powershell
python tools/testing/wine/runWineTests.py `
  --d3d9-group stateblock `
  --graphics-mode single-threaded-jit `
  --graphics-build-dir C:/graphics/st-jit `
  --graphics-filesystem C:/graphics/TinyCore15Wine11.0.zip `
  --graphics-tests-archive C:/graphics/wine_tests_graphics.zip `
  --graphics-baseline tools/testing/wine/graphics-baseline-v39-candidate.json `
  --webgl-test-divergences tools/testing/wine/webgl-test-divergences-v39.json `
  --graphics-cleanup-wait-seconds 15
```

Use `--ddraw-group`, `--d3d8-group`, `--d3d9-group`, `--d3dx9-group`, or
`--d3dxof-group` to select groups. `--graphics-test-executable` can supply one
PE32 executable directly. `--graphics-headless` selects headless Chrome.
`--native-wine-root` selects the native comparison path; browser cleanup
options do not apply to that path. Run `--help` for the full suite selections.

Exact baselines include assertions, TODOs, failures, skips and failure records.
The live Wine runner also requires the shell exit status to match the failure
count capped at 255. A passing summary cannot hide a missing or wrong exit
status. `--no-graphics-baseline` is for exploration, not acceptance.

## Completion and retained artifacts

The browser backend hashes runtime files, the root ZIP, the test executable
and the generated app ZIP before serving them. It verifies those inputs again
after execution and fails a run whose inputs changed. `build-identity.json`,
the browser manifest and the launch URL share a build ID. Source revision and
dirty-state labels are explicit optional inputs, never inferred from a checkout
for an existing binary. Use `--graphics-build-commit FULL_OBJECT_ID` and
`--graphics-build-source-dirty true` when those labels are known.

The shell records the test status before wineserver cleanup, records both kill
and wait status, and emits the cleanup marker only after the wait succeeds.
The observation period catches late browser errors. Partial guest output,
startup state and per-cycle logs remain available after a timeout. Once the
server receives a completion payload, older progress requests cannot replace it.

Each run retains manifests, guest output, the complete Chrome log, browser
payload, HTTP log and generated app ZIP. A repeated focused probe records each
cycle's assertions, process result and cleanup rather than trusting the final
cycle alone. Ordinary historical artifacts without exit-status metadata remain
readable; they do not provide current exit-status evidence.

## Matrices and independent audits

`runGraphicsMatrix.py` accepts repeated `--build MODE=DIR` selections plus
`--filesystem`, `--tests-archive`, `--baseline`, `--divergences` and a new
`--output` directory. Use `--full` to include large visual groups and
`--stop-on-failure` to preserve the first failure and an incomplete matrix.
Its runtime-candidate baseline changes only the selected runtime identity;
reviewed assertion and failure expectations are preserved.

`auditGraphicsMatrix.py MATRIX.json --output AUDIT.json` checks retained
Chrome diagnostics and completed cleanup for every recorded row.
`auditGraphicsCoverage.py --help` describes the stricter full-grid audit,
which requires all groups in all five suites and all four configured modes.
Count reviews cannot waive assertion failures, timeouts or browser warnings.
These auditors read existing evidence without launching a browser.

The opt-in [Jenkins graphics pipeline](../../jenkins/graphics.Jenkinsfile) and its
input configuration are documented in the existing
[Jenkins instructions](../../jenkins/instructions.md#wine-graphics-ci).

## Focused probes and game checks

`tests/d3d9_display_modes_probe.c` checks Boxedwine's virtual display modes on
high-refresh hosts. Compile it with:

```sh
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror \
  tools/testing/wine/tests/d3d9_display_modes_probe.c -ld3d9 -lgdi32 \
  -o d3d9-display-modes.exe
```

Run with the normal Wine D3D9 renderer in a disposable Boxedwine root. Keep a
native UI engine's stdin open until it exits. The probe requires exactly one
60 Hz and one current-refresh entry for 640x480, 800x600, and 1024x768 in both
16-bit and 32-bit color, checks repeated enumeration, and creates, clears, and
presents a fullscreen 60 Hz device. These are virtual-display requirements,
not requirements for physical monitors. On the Windows 240 Hz host, the original
engine failed six missing-mode checks; the corrected engine passed all 80
checks. Counts depend on the desktop's available resolutions and refresh rates.

`tests/d3d9_swvp_constants_probe.c` checks D3D9 hardware/software/mixed-device
float-constant limits, state blocks, and pixel readback using relative
addresses at registers 256, 1023, and 8191. Compile it with:

```sh
i686-w64-mingw32-gcc -O2 -Wall \
  tools/testing/wine/tests/d3d9_swvp_constants_probe.c -ld3d9 -lgdi32 -o swvp.exe
```

The first optional argument writes results to a Windows path. The second,
`disable-a8`, checks that A8 render targets are hidden while ordinary A8
textures remain available; configure `WINE_D3D_CONFIG=DisableA8=1` externally
or select XP or earlier with no explicit override. Native Windows passed
207 checks; the original Wine 11 filesystem failed 64; patched WineD3D with
the A8 override passed all 210. These are native OpenGL results, not WebGL
qualification. See [the Sims 2 investigation](../../../docs/sims2-wined3d.md).
Run fullscreen probes separately from an active game, since display changes
can interfere with the game under observation.

The SWVP probe also checks high-register-only updates, writes spanning the
255/256 and 1023/1024 boundaries, cached shader switches with different local
constants, fixed-function transitions, and state blocks applied after drawing.
The expanded probe passes 482 checks with the A8 override on native OpenGL.

`tests/d3d9_swvp_context_probe.c` is a Wine-specific GL cleanup regression:

```sh
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror \
  tools/testing/wine/tests/d3d9_swvp_context_probe.c \
  -ld3d9 -lopengl32 -lgdi32 -o swvp-context.exe
```

Run it inside Boxedwine with `WINE_D3D_CONFIG=csmt=0`. It creates an SWVP
constant buffer, then protects the same buffer name in an unrelated WGL
context while releasing the D3D device. The first argument optionally names
a Windows results file. All 17 checks pass with context-owned buffer cleanup.

`tests/d3d9_a8_shadow_probe.c` compares ordinary A8 sampling, A8 render-target
clears, fixed-function and pixel-shader writes, and the multiplicative blend
used by Sims 2's shadow draw. Build with the command in its header; the optional
first argument is a Windows output filename. Set `WINE_D3D_CONFIG=DisableA8=0`
for coverage regardless of the emulated Windows version.
Unsupported render targets are reported and skipped. Native Windows passes
180 checks; the original Wine 11 OpenGL package fails five readback comparisons
because clears and fixed-function writes store red instead of alpha. These
known failures are diagnostic, not a passing release gate. The final shadow
draw produces black RGB on both implementations; see the investigation above.

`tests/d3d9_a8_caps_probe.c` checks the emulated Windows version, ordinary A8
texture/filtering support, A8 render-target texture/surface/blending support,
and the RGBA render-target fallback. Compile using the command in its header,
then run `a8-caps.exe output.txt enabled|disabled expected-major expected-minor`.
Configure the prefix externally before each new process. On a host supporting
A8 render targets, check these cases:

- No override: 98, Me, 2000, XP and Server 2003 disable A8 targets; Vista, 7
  and 10 retain support.
- Explicit global `DisableA8=0` on XP and `1` on Vista reverse those defaults.
- Per-application values override the opposite global values; environment
  values override the opposite per-application/global values.
- Per-application Windows versions override the prefix's Windows version.

This is a capability-policy test, separate from the known-failing A8 rendering
diagnostic. It never changes registry values itself. The 16 configuration cases
above passed 160 checks on the native OpenGL test host; the updated SWVP probe
also passed all 210 checks. See the investigation for the Windows 10 version
query correction and the recorded results.

The v41 regressions use `--probe index-boundaries` and
`--probe ddraw-rgb10-masks`. Compile their sources with the MinGW commands in
[`d3d9_index_boundaries_probe.c`](tests/d3d9_index_boundaries_probe.c) and
[`ddraw_rgb10_masks_probe.c`](tests/ddraw_rgb10_masks_probe.c), then pass the
resulting PE32 executables, candidate filesystem and runtime explicitly:

```bash
python3 tools/testing/wine/runGraphicsProbe.py --probe index-boundaries \
  --executable /path/to/D3D9IndexBoundariesProbe.exe \
  --filesystem /path/to/candidate.zip \
  --build-dir project/emscripten/Deploy/Web/SingleThreadedJit \
  --mode single-threaded-jit --headless --output /path/to/new-run
```

The index probe checks 76 draws: 16/32-bit indices, nonzero starts, positive
and negative bases, user-pointer draws with a high minimum index, index 65535,
flat/smooth shading, triangle lists/strips/fans and line lists/strips. The
DirectDraw probe checks surface creation, reported masks and exact packed
fills in system and video memory. Neither probe skips unsupported cases.

DirectDraw texture enumeration does not advertise RGB10. Check its internal
forward mapping separately with the actual functions from the selected Wine
tree, then run the resulting executable on Windows (no graphics device needed):

```bash
python3 tools/testing/wine/buildDDrawRGB10MapperProbe.py \
  --wine-source /path/to/patched-wine --output /path/to/new-mapper-build
```

The mapper probe checks each mask independently, the reverse mapping, rejection
of the old incorrect layout and an unchanged 8-bit format. A round trip alone
would not detect two mutually consistent but incorrect mappings.

- `runGraphicsProbe.py` runs the versioned standalone probes with explicit
  executable, filesystem, build directory, mode and output. `--repeat` retains
  every launch; `--cleanup-wait-seconds 15` requires late-error observation.
  D3DX, texgen, mapped-buffer and shader-failure probes have additional audits
  against pinned reference records. Fault-injection options require the separate
  test-only Wine patches and are not production configuration.
- `buildPointSizeProbes.py` and `buildFloatVisualProbes.py` prepare focused Wine
  visual tests. Use a matching configured Wine source/build pair and serialize
  access to it; the builders preserve the original source and executable.
- `runWebGLFloatSamples.py` and `runWebGLRGB10Transfers.py` test raw browser
  formats and transfers. The extension and sample-list controls provide
  restricted-capability comparisons; their auditors inspect pixels and errors.
- `buildSampleMaskProbes.py` / `runSampleMaskProbe.py` cover mask transitions,
  cached programs, target changes and extension absence. `buildP8CopyProbe.py`
  / `runP8CopyProbe.py` cover offscreen palette conversion and final display.
- `prepareGameCapture.py` prepares isolated inputs for `captureGame.mjs`.
  `compareGameFrames.py` compares equal-sized compositor frames with explicit
  regions and tolerances. Install `requirements-frames.txt` for frame analysis.
  Native canvas dimensions, lifecycle events and frame hashes are retained.
- `runMechWarriorProbe.py`, `runSdkInputProbe.py`, `runShadowMapProbe.py` and
  `runCursorQueryProbe.mjs` drive specific scene/input checkpoints. The cursor
  tools include pointer-lock and GDI checks. `runGamePerformanceControl.py`
  validates the presentation-timing observer using a controlled workload.
- `runProcessKillProbe.py` runs the existing Linux process-lifetime probes
  through the shared browser harness with process-return observation.

Use each tool's `--help` or its documented positional arguments. Run browser
graphics tests serially without another game or graphics workload on the host.
Wine suite results, focused probes, game frames and performance measurements
provide separate evidence; none alone establishes compatibility with every game.

`indexWebglTestPolicy.py` and `indexWebglTestChanges.py` map policy edits and
every test hunk to exact upstream/patched source locations. They expose removed
assertions and changed predicates without deciding whether those changes are
acceptable or updating the baseline.

## Earlier published baselines and native comparison

The following retained reference material describes the earlier public bundles
and native comparison workflows. Use the explicit current candidate inputs and
completion requirements above when testing this branch.

## DirectDraw baseline

Start with Wine's small DirectDraw `refcount` group:

```powershell
python tools/testing/wine/runWineTests.py `
  --ddraw-group refcount `
  --graphics-filesystem "$env:APPDATA\Boxedwine\FileSystems2\boxedwine.3.zip"
```

Repeat `--ddraw-group` to select more groups from the same suite. D3D8, D3D9,
D3DX9, and D3DXOF are available through `--d3d8-group`, `--d3d9-group`,
`--d3dx9-group`, and `--d3dxof-group`, respectively.

For example, run the D3D8 device group with:

```powershell
python tools/testing/wine/runWineTests.py `
  --d3d8-group device `
  --graphics-filesystem "$env:APPDATA\Boxedwine\FileSystems2\boxedwine.3.zip"
```

By default the runner extracts the selected suite's executable from
`tools/testing/wine/wine_tests_v6.zip`. Use `--graphics-test-executable PATH` to
override the bundled executable while developing a new Wine patch.

The defaults use:

- `project/emscripten/Deploy/Web/SingleThreaded`
- `%APPDATA%\Boxedwine\FileSystems2\boxedwine.3.zip`
- a visible isolated Chrome window
- a 1,200-second timeout

Pass `--graphics-headless` for Chrome's new headless mode. A visible run is the
primary baseline because it is closer to normal game launches.

Each invocation creates a timestamped directory below
`~/.cache/boxedwine/wineTests/runs/<timestamp>/graphics` containing:

- `manifest.json`: inputs, hashes, browser identity, result counts, and status
- `wine.log`: the complete BoxedWine and Wine output text
- `chrome.log`: Chrome process output
- `browser-payload.json`: the final browser snapshot and console tail
- `server.log`: local HTTP requests
- `input/<suite>-<group>.zip`: the exact generated app ZIP

The current injected harness runs the Wine test through `/bin/sh`, records
the test exit status, and waits for wineserver cleanup. The exact baseline
counts and failure identities remain required; use the cleanup-observation
option described above to detect late browser errors. The older counts below
document the published baseline and do not replace the selected v38 manifest.

The July 31, 2026 source-color-key checkpoint expands the `ddraw1` baseline to
19,640 assertions, 59 todo results, 0 failures, and 20 skips. Ordinary RGB
`OFFSCREENPLAIN` source-color-key blits use WineD3D's CPU fallback under WebGL,
including packed RGB formats and GPU-authoritative destinations. The test keeps
the surface result checks enabled for every A4R4G4B4 key value; only the later
A4R4G4B4 texture-sampling draw is classified as unimplemented emulation and
skipped. The final exact production-input run is `20260731-154330-658016`; candidate
single-threaded and `SingleThreadedJit` runs are `20260731-151954-785600` and
`20260731-152132-431391`.

## Supported suites

```text
ddraw:    d3d, ddraw1, ddraw2, ddraw4, ddraw7, ddrawmodes, dsurface,
          refcount, visual
d3d8:     device, stateblock, visual
d3d9:     d3d9ex, device, stateblock, visual
d3dx9_43: asm, core, effect, line, math, mesh, shader, surface, texture,
          volume, xfile
d3dxof:   d3dxof
```

The browser backend executes each selected group separately. This keeps every
browser, Wine prefix, timeout, and artifact set isolated. Exposing other
Emscripten modes should follow after the single-threaded non-JIT baselines are
reliable.

## Exact result baseline

The September 6 v11 refresh and exception audit are recorded in
[WEBGL_REVIEW.md](WEBGL_REVIEW.md). The July baseline remains the accepted
reference while newly exposed failures are investigated. That review also
documents an independent clip-plane probe that detects a defect hidden by a
whole-test WebGL skip.

The optional clip-distance implementation in WebGL source series v60 has a
dedicated [rendering regression](tests/d3d9_clip_distances_repro.c). Build it with
the MinGW command in its header and run it through the selected Boxedwine/Wine
backend. Require `D3D9_CLIP SUMMARY checks=725 failures=0 cases=24`; the recorder's
success exit code alone does not prove the guest assertions passed. The test
checks fixed-function and VS 2.0 clipping with hardware/software vertex
processing, plane changes, two enabled planes, and disable/re-enable behavior.
Its `absent` argument instead requires zero advertised planes. Pair that
control with [d3d9_clip_planes_repro.c](tests/d3d9_clip_planes_repro.c), which
also verifies rejected Get/SetClipPlane calls and untouched output buffers when
planes are unavailable. Existing Wine test expectations remain unchanged.

`graphics-baseline-v1.json` covers every supported DirectDraw, D3D8, D3D9,
D3DX9, and D3DXOF group. It records exact assertion, todo, failure, and skip
counts plus accepted Wine source locations. The default runner rejects any
count change, including reduced assertion coverage, added skips, or a known
failure unexpectedly disappearing. That makes improvements visible for review
instead of silently changing what the suite accepts.

Before Chrome starts, the runner also verifies the selected root ZIP,
`boxedwine.wasm`, and suite test executable against the SHA-256 values stored
with the baseline. This prevents exact result expectations from being applied
silently to different inputs.

For an exploratory run against a newly built test executable or runtime, bypass
the exact policy explicitly:

```powershell
python tools/testing/wine/runWineTests.py `
  --d3d9-group stateblock `
  --no-graphics-baseline
```

After reviewing the run's complete manifest and failure records, update the
versioned JSON deliberately and rerun without `--no-graphics-baseline`.
`--graphics-baseline PATH` can select a candidate baseline without replacing
the default file. The run manifest records the applied path, schema, baseline
ID, and baseline-file SHA-256.

## WebGL test-divergence inventory

The v6 browser executables include WebGL-specific changes to nine Wine test
source files. Those changes are physically isolated in
`webgl-tests-against-wine-11.0.patch`; none of the
build/configuration, adapter/context/capability, shader/GLSL ES,
texture-transfer, GLSL blitter/batching, DirectDraw runtime/presentation,
D3DX9 assets/compatibility, D3DXOF parser-hardening, WineD3D
draw/state/query, or D3D8/D3D9 compatibility/diagnostics production patches
contains Wine test files.
`webgl-test-divergences-v2.json` pins the ordered patch series and the official
Wine 11 source commit, then classifies all 41 unique added
`skip()` rules (63 calls) and all 14 unique added `todo_wine_if()` rules
(44 calls) into exactly one of:

- `intentional_webgl_limit`
- `unimplemented_emulation`
- `defect_to_fix`

Validate the inventory directly with:

```bash
python3 tools/testing/wine/webglTestDivergences.py
```

The browser runner performs the same validation before launch and
`graphics-baseline-v1.json` pins the divergence-manifest SHA-256. It rejects a
test hunk in any production patch, a non-test hunk in the test patch, an
overlapping file, or a new/unclassified skip or todo before execution. The run
manifest records every production patch ID, category, path, hash, and file
count plus the test patch and divergence policy identity.

The first exact browser proof through the fully named production patch series
completed the D3D8 `stateblock` group's 9,283 assertions with no todo results,
failures, or skips:

```text
C:\Users\james\.cache\boxedwine\wineTests\runs\20260730-093624-044892
```

## Native pure-i386 Wine comparison

On Linux or WSL, add `--native-wine-root` to run the selected v6 PE32
executable directly in a native 32-bit Wine build instead of Chrome:

```bash
python3 tools/testing/wine/runWineTests.py \
  --d3d9-group stateblock \
  --native-wine-root \
    /home/james/Boxedwine-native-buildwine/tools/buildWine/wine-git
```

The runner requires an X display, verifies that `wine`, `wine-preloader`, and
`wineserver` are ELF32/i386, and creates a fresh `WINEARCH=win32` prefix for
every group. It always asks wineserver to stop and waits for shutdown.
Successful prefixes are removed; failed and incomplete prefixes are retained
with the log.

Both in-source and out-of-tree Wine builds are supported. For an out-of-tree
build, the runner reads `srcdir` from the generated `Makefile` and records the
commit and dirty state from that source checkout while hashing runtime files
from the selected build directory.

`native-graphics-baseline-v1.json` is enabled by default in native mode. It
pins the Wine version and source commit, the native loader/server and relevant
DirectX/OpenGL runtime binaries, and all five v6 graphics-test executables.
The exact stable subset is:

```text
ddraw:     refcount
d3d8:      stateblock
d3d9:      stateblock
d3dx9_43:  core, line, math
d3dxof:    d3dxof
```

Those seven groups pass with the same assertion/todo/skip counts as WebGL,
except native D3DX9 `math` has 0 failures while WebGL has the separately
accepted `math.c:1557` failure. Exact native proof artifacts are:

- D3DX9 `core`, `line`, and `math`:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184114-684499`
- DirectDraw `refcount`:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184141-481489`
- D3D8 `stateblock`:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184153-283257`
- D3D9 `stateblock`:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184205-040643`
- D3DXOF:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184217-574844`

The patched v6 executables take their native path when the WebGL runtime is
not detected, so the same binary is compared on both sides. Under WSLg,
display-mode-changing D3D8 `device` and `visual` runs do not reach their final
Wine summaries: WSLg exposes a fixed 1920x1080 mode and reports that the
32-bit DRI3 device is unavailable. They are deliberately excluded from the
exact native baseline rather than recorded as conformance results. Other
groups remain available for investigation with
`--no-native-graphics-baseline`.

A clean official Wine 11 source checkout at commit
`db11d0fe6a169c457e23d007e20404643d067aa8` was also used to build unmodified
PE32/i386 graphics tests. Running those executables with
`--graphics-test-executable` produced an exact count match with the adapted v6
executables for all seven stable native groups above. The clean-test proof
artifacts are:

- DirectDraw `refcount`:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184756-556595`
- D3D8 `stateblock`:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184809-147273`
- D3D9 `stateblock`:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184820-835794`
- D3DX9 `core`, `line`, and `math`:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184835-481538`
- D3DXOF:
  `/home/james/.cache/boxedwine/wineTests/runs/20260729-184903-133859`

Their executable hashes and build location are versioned in
`webgl-test-divergences-v2.json`. This proves that the selected native
comparison groups do not depend on the WebGL-only test branches; browser
groups that exercise those branches still use the classified adapted tests.

### Patched Wine WebGL-off audit

On July 30, 2026 the complete production patch series was built as native
pure-i386 Wine at:

```text
/home/james/webgl/boxedwine-webgl-wine-build/wine-native32-webgl-off
```

With `WINE_D3D_CONFIG=webgl=0,webgl_glsl_es=0`, all seven stable groups matched
the pinned upstream counts exactly:

| Group | Assertions | Todo | Failures | Skipped | Artifact |
| --- | ---: | ---: | ---: | ---: | --- |
| DirectDraw `refcount` | 96 | 10 | 0 | 0 | `20260730-193847-867225` |
| D3D8 `stateblock` | 9,283 | 0 | 0 | 0 | `20260730-193900-791853` |
| D3D9 `stateblock` | 14,738 | 0 | 0 | 0 | `20260730-193914-527956` |
| D3DX9 `core` | 1,485 | 99 | 0 | 0 | `20260730-194510-532953` |
| D3DX9 `line` | 23 | 0 | 0 | 0 | `20260730-193927-532582` |
| D3DX9 `math` | 32,509 | 0 | 0 | 0 | `20260730-193927-532582` |
| D3DXOF `d3dxof` | 192 | 0 | 0 | 0 | `20260730-194003-119040` |

The artifact IDs above are directories below
`/home/james/.cache/boxedwine/wineTests/runs/`. The temporary native build uses
the 32-bit cross-architecture pkg-config metadata so D3DX font creation is
covered by the `core` group.

The audit then changed `wined3d_settings.webgl` and
`wined3d_settings.webgl_glsl_es` to default to false. With
`WINE_D3D_CONFIG` completely unset, DirectDraw `refcount`, D3D8 `stateblock`,
and D3D9 `stateblock` again passed with the exact counts above:

- DirectDraw: `20260730-194612-311594`
- D3D8: `20260730-194623-533377`
- D3D9: `20260730-194635-460075`

The Emscripten launcher continues to set
`WINE_D3D_CONFIG=webgl=1,webgl_glsl_es=1`. A temporary copy of
`boxedwine.3.zip` containing the rebuilt DLLs passed the browser DirectDraw
`refcount` group with 96 assertions, 10 todo results, and no failure or skip:

```text
/home/james/.cache/boxedwine/wineTests/runs/20260730-195319-148286
```

After that temporary-root proof, the rebuilt PE32/i386 DLLs were promoted to
the production v3/v10 full filesystems in place. `ddraw.dll` is 867,870 bytes
with SHA-256
`de922af65811c0a339eb16f318e7f71b58f73f2f421446b56e4bde603b6e236b`;
`wined3d.dll` is 3,982,469 bytes with SHA-256
`40e06c9d00981e687645073f6cd8a0eaace8c42e5e5ed0891768f44154947725`.
The real promoted `boxedwine.3.zip` then passed the exact browser baseline for
DirectDraw `refcount` with the same 96 assertions, 10 todo results, and no
failure or skip:

```text
/home/james/.cache/boxedwine/wineTests/runs/20260730-201206-240999
```

## D3D8 baseline

All three D3D8 groups passed in visible Chrome on July 29, 2026 with
`boxedwine.3.zip` and the packaged `wine_tests_v6.zip`:

| Group | Assertions | Todo | Failures | Skipped | Duration |
| --- | ---: | ---: | ---: | ---: | ---: |
| `device` | 54,926 | 36 | 0 | 13 | 84.954 s |
| `stateblock` | 9,283 | 0 | 0 | 0 | 12.937 s |
| `visual` | 20,712 | 17 | 0 | 15 | 536.954 s |

No D3D8 failures are accepted by the runner. The test executable is PE32/i386
with SHA-256
`c132f99ff3bd8547d10412a14aed127233ff001218ba5a6f81c702287d81f81f`.

## D3D9 baseline

All four D3D9 groups passed in visible Chrome on July 29, 2026 with
`boxedwine.3.zip` SHA-256
`5bec857d928fbf3c9d570a61d91c2f4983e283d3f11ca986031d08e2aee8b699`,
the packaged `wine_tests_v6.zip`, and the single-threaded non-JIT
`boxedwine.wasm` SHA-256
`24f582ca16e04b8cbdc2fee22d5e87bdf4ce2b8aa0a631f65aaebbb58c3074b5`:

| Group | Assertions | Todo | Failures | Skipped | Duration | Wasm heap |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `stateblock` | 14,738 | 0 | 0 | 0 | 14.000 s | 536,870,912 |
| `device` | 55,282 | 127 | 0 | 23 | 59.063 s | 637,599,744 |
| `d3d9ex` | 2,104 | 77 | 0 | 45 | 37.063 s | 536,870,912 |
| `visual` | 25,350 | 40 | 0 | 50 | 385.015 s | 739,573,760 |

The first current-root `visual` run intermittently read black after
`Present()` in `test_vshader_float16()`. Chrome reported that
`glReadPixels()` ran with `GL_NONE`, even though WineD3D had just selected
`GL_COLOR_ATTACHMENT0`. Instrumentation showed Wine's expected and actual
framebuffer/read-buffer state were both correct immediately before BoxedWine
yielded to the single-threaded browser loop. Reasserting the state in WineD3D
therefore could not make the two separate guest GL calls atomic.

BoxedWine now remembers the guest's latest `glReadBuffer()` selection and
replays it inside the same Emscripten host callback that calls
`glReadPixels()`. The stale runtime reproduced 2 failures in 5,700 assertions
over 100 focused iterations; the rebuilt runtime completed the same stress
test with 0 failures. The complete official visual group then passed with no
`GL_NONE` readback error. This is a BoxedWine runtime fix, so the Wine patch,
`boxedwine.3.zip`, and the v10 Wine filesystems do not need new DLL payloads.

Run artifacts:

- `stateblock`, `device`, and `d3d9ex`:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-161747-083033`
- official `visual`:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-161106-545428`
- focused 100-iteration proof:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-160755-585731`
- stale-runtime A/B control:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-160508-472056`

The permanent `tools/testing/opengl` regression is
`readbuffer-yield-replay`, run by `tools/testing/opengl/runBrowserTest.py`. It
forces the underlying WebGL2 read buffer to `NONE` while the single-threaded
guest is yielded, then checks the guest readback numerically. The current
runtime passes:
`C:\Users\james\.cache\boxedwine\openglTests\runs\20260729-170838-962640-cbc37e`.
The pre-fix `20260729020709/st` runtime fails with
`GL_INVALID_OPERATION (1282)`:
`C:\Users\james\.cache\boxedwine\openglTests\runs\20260729-170801-930070`.

No D3D9 failures are accepted by the runner. The July 29 packaged PE32/i386
`d3d9_test.exe` had SHA-256
`7811a1ad1330e84f997ca9897c08103f2aab9d5767205286ccd938e0e00d9c3a`.
The rebuilt native x64 BoxedWine fast suite passed all 756 tests, and the
Linux-hosted Wine runner suite passed all 109 tests after this runtime change.

### D3D9 sRGB clear correction

On July 30, 2026 the WebGL WineD3D path gained deterministic sRGB conversion
for render-target clears. WebGL still reports `D3DUSAGE_QUERY_SRGBWRITE` as
unsupported because it cannot expose desktop framebuffer-sRGB control
generally. WineD3D now also clamps `ARB_FRAMEBUFFER_SRGB` from its WebGL GL
capabilities and CPU-converts clear colours whenever
`D3DRS_SRGBWRITEENABLE` is set. Desktop WineD3D keeps its existing path.

That allowed the broad WebGL skip in D3D9 `clear_test()` to be removed. The
focused clear-only executable passed 261 assertions with 0 failures, and the
complete unskipped loose visual executable passed 25,406 assertions with
40 todo results, 0 failures, and 49 skips:

- focused proof:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260730-101551-867702`
- complete loose-executable proof:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260730-101628-582791`

The finalized in-place inputs are:

- `boxedwine.3.zip` and `TinyCore15Wine11.0-v10-candidate.zip`
  (157,980,580 bytes):
  `2fad01442a3ce237dbb4a4725522b4c5ac686b4504f1770f1e10946688e6b636`
- `boxedwine.gdi.3.zip` (157,980,700 bytes):
  `5f765beb539e7cf21008392acfd78fd74f7d7603e54ea8dbd3550094ff92318d`
- single-threaded non-JIT `boxedwine.wasm`:
  `005c8fd96d33c11fab8680b2502f699b848623f1f99d00ba674d1512e963a225`
- packaged `ddraw.dll`:
  `59046d81fe044150d1e834604860f5f7f8ffc5c9224efc90ce8f40da044d3160`
- packaged `wined3d.dll`:
  `3b2b29f5275d1b40626f2783cffa1e0a142099cb4daa335b81ffb78deb487910`
- packaged `ddraw_test.exe`:
  `094a89f7799812a33c5741221ccb0cf02455f4b2f31e30bce5272ce3caae30cf`
- `wine_tests_v6.zip` (11,990,501 bytes):
  `eba177bb5c742cdb26a0ddce99e16d71a35ac85ec277759459b0c231ce9c155f`
- packaged `d3d9_test.exe`:
  `1d42eb50ada90f7d2e4b9bb145c2a36ce5caac5730be9c1115e9d766b0d656b6`

The exact packaged checkpoint passed `stateblock`, `device`, and `d3d9ex`.
Its first visual attempt recorded one intermittent black back-buffer read in
`test_flip()` at `visual.c:22153`; the exact isolated visual rerun passed all
25,406 assertions. The baseline remains at zero accepted failures and no
retry exception was added:

- combined D3D9 artifact:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260730-103900-127214`
- exact isolated visual pass:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260730-105756-283695`
- exact native D3D9 `stateblock` pass with the rebuilt executable:
  `/home/james/.cache/boxedwine/wineTests/runs/20260730-111138-051897`

### D3D9 vPos fragment-coordinate shader correction

On July 31, 2026 Wine's GLSL ES fragment-coordinate path was corrected so
`test_fragment_coords()` no longer needs a WebGL skip. WineD3D generated
`vpos.w = 1 / vpos.w;`; WebGL2's GLSL ES compiler rejects the mixed integer
and floating-point division. Generating `1.0 / vpos.w` instead produces a
valid shader. A direct WebGL2 compiler probe confirmed the original shader
failed and the corrected shader compiled, and the test's four expected pixels
then matched without a WebGL Y-origin adjustment.

The focused 57-assertion fragment-coordinate test passes with no todo,
failure, or skip in all three comparison modes:

- single-threaded non-JIT:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-170414-255282`
- single-threaded JIT:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-170414-261186`
- native Wine:
  `/home/james/.cache/boxedwine/wineTests/runs/20260731-164135-001859`

The final clean Wine patch-series build is packaged in place without a
version bump. Its exact inputs are:

- `boxedwine.3.zip` and `TinyCore15Wine11.0-v10-candidate.zip`
  (157,980,576 bytes):
  `e38234f93e85b1714c54f87ec3246a8275683b091219a8a4651ea7e3acd16b79`
- `boxedwine.gdi.3.zip` (157,980,696 bytes):
  `fe18720cd7b85c84764ef950e14e643ff3e0a58e6174fd3039ef8d0831670919`
- packaged `wined3d.dll`:
  `e82ce3d3f2b572722f42f8f9ce26fc8edbc55c107ca7908e8ff947f64b1018f6`
- packaged `d3d9_test.exe`:
  `15dae3b495e38d496ccb7858f734fce33811d84364404da8093c3d1a8f507916`
- `wine_tests_v6.zip` (11,990,014 bytes):
  `0a9e9b8c33fe33648fefeaa9408939121a60fe6ea1d7e06c4b4838ad5f288487`
- WebGL divergence manifest:
  `884b32dee777967c060aa94613e3ea6668826a34eba2f3c5493c3df26b6a6f8b`

The exact packaged D3D9 `visual` group passed 25,459 assertions with 40 todo
results, 0 failures, and 48 skips in 910.063 seconds:

```text
C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-172027-042093
```

An otherwise clean attempt reached the runner's former 900-second limit just
before the Wine summary. Because the previous exact pass had already taken
867.360 seconds and this pass needed 910.063 seconds, the default graphics
timeout is now 1,200 seconds. The incomplete timeout artifact is retained at
`C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-170512-006839`.

The same final archives also passed the exact DirectDraw `ddraw1` baseline:
19,640 assertions, 59 todo results, 0 failures, and 20 skips in 172.500
seconds. This confirms that the DirectDraw and color-key sources restored in
the clean patch-series build remain present:

```text
C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-173601-212796
```

### D3D9 lockable-depth capability correction

On July 31, 2026 the WebGL profile stopped advertising
`D3DFMT_D16_LOCKABLE`. WineD3D's current WebGL path does not have a complete
GPU-to-CPU depth download after clears and draws, so the format previously
returned stale CPU data from `LockRect()`. Standard non-lockable depth formats
remain supported. The test-only WebGL skip was removed; Wine's existing
unsupported-format path now records `D3DFMT_D16_LOCKABLE is not supported.`

The focused clear-and-lock test passes in both Emscripten modes with 18
assertions, 0 todo results, 0 failures, and 1 upstream skip:

- single-threaded non-JIT:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-181137-311835`
- single-threaded JIT:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-183527-924106`

The final single-threaded non-JIT exact `visual` baseline passed 25,431
assertions with 40 todo results, 0 failures, and 48 skips in 869.125 seconds:

```text
C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-183617-722284
```

The 28-assertion reduction from the prior baseline is entirely below Wine's
lockable-depth capability check. The current checkpoint artifacts are:

- `boxedwine.3.zip` and `TinyCore15Wine11.0-v10-candidate.zip`
  (157,980,607 bytes):
  `a6c2a2a0d902f2725b95f4ae58dd2a1a21acc00aae74d8ab82fa551cbc67f8d1`
- `boxedwine.gdi.3.zip` (157,980,727 bytes):
  `641f8135265c00efae5f2ec40ebfed6dd404148d23feaab969b64e95dbb63ce5`
- packaged `wined3d.dll`:
  `4b8ba863aae0f936d06eaed835b62cd0ad5eb8fb49297526d6317c66e11f6b4f`
- packaged `d3d9_test.exe`:
  `8f690c501950a3cd8f6e25ff5920b3eefab229390e41a5b4ecb86ce8bca133bc`
- `wine_tests_v6.zip` (11,989,896 bytes):
  `4fab1b0fb27a15a8f1a136acaa70b1d5bfeaa32addee2252372e72a60828185e`
- WebGL divergence manifest:
  `d45deefa5a520395176ff21f7345c01bd4bc8623e8d85307175c6cc11973d540`

### D3D9 depth preservation across presentation

On July 31, 2026 the WebGL-specific skip around D3D9 `z_range_test()` was
removed. The current framebuffer path already preserves the auto depth-stencil
surface across `Present()`; the depth value cleared to `0.75` remains available
to the fixed-function, transformed-vertex, and vertex-shader draw paths after
presentation. No production WineD3D or BoxedWine change was required.

The focused unskipped test passed 109 assertions with 0 todo results,
0 failures, and 0 skips in both Emscripten modes:

- single-threaded non-JIT:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-185732-863165`
- single-threaded JIT:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-185830-249013`

The complete single-threaded non-JIT `visual` group then passed 25,537
assertions with 40 todo results, 0 failures, and 47 skips in 872.281 seconds.
The retained result and all input hashes pass the updated exact-baseline gate:

```text
C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-190136-545602
```

The rebuilt executable also passed native Wine's `stateblock` group:
`/home/james/.cache/boxedwine/wineTests/runs/20260731-191757-188332`.

The three v3/v10 filesystem ZIPs and all production DLL hashes are unchanged.
Only the test bundle needs publishing:

- packaged `d3d9_test.exe`:
  `589e5b7e22ba8a7365d6d1336fdb171c9303412e1c1cecbf54a22079f03a6f34`
- `wine_tests_v6.zip` (11,989,746 bytes):
  `4d476c2c915b566b3eefa7bb32c430e280432400ae3f1eff777e28dbcde04406`
- WebGL divergence manifest:
  `16dac4bc902452121918921bd1ff563a9e858d23059a111a30e055349b260c86`

### D3D9 partial depth copies across render targets

On July 31, 2026 the WebGL-specific skip around D3D9
`depth_buffer2_test()` was removed. The existing WineD3D path already
preserves the partial depth updates made while switching between 640x480 and
480x360 render targets, so no production DLL or filesystem change was needed.

The focused unskipped test passed 87 assertions with 0 todo results,
0 failures, and 0 skips in both Emscripten modes:

- single-threaded non-JIT:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-192838-838631`
- single-threaded JIT:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-193128-024867`

The complete single-threaded non-JIT `visual` group passed 25,623 assertions
with 40 todo results, 0 failures, and 46 skips in 879.187 seconds:

```text
C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-193239-604715
```

The exact final executable also passed native Wine's `stateblock` group:
`/home/james/.cache/boxedwine/wineTests/runs/20260731-195454-640310`.

The broader D3D9 `depth_buffer_test()` remains skipped. Its focused unskipped
run completed 93 assertions but exposed five green-to-red pixel failures after
switching among 320x240, 480x360, and 640x480 render targets. That is a genuine
compatible depth-renderbuffer synchronization defect and is the next
production implementation target; it was not converted into an accepted
failure.

The three v3/v10 filesystem ZIPs and all production DLL hashes are unchanged.
Only the test bundle needs publishing:

- packaged `d3d9_test.exe`:
  `079d41e459b9e9929e0f667cf48bb343ad14733650b5b2ad0b505249fcff410d`
- `wine_tests_v6.zip` (11,989,636 bytes):
  `9905ac1a1c83517797b8831632315c9b497df2dd4708e2dd034abeadc52b5ce8`
- WebGL divergence manifest:
  `28aacde09a60bf3ec3d05c15c725fdc3de33f0da2f3a74acdddcd4d6b146fe37`

### D3D8/D3D9 compatible depth renderbuffer synchronization

On July 31, 2026 the remaining D3D8 and D3D9 `depth_buffer_test()` WebGL
skips were removed. WebGL requires framebuffer attachments to have matching
dimensions, while D3D permits a depth-stencil surface to be larger than the
current render target. WineD3D already created size-compatible renderbuffers,
but it did not preserve their contents when switching among 320x240, 480x360,
and 640x480 render targets.

The WebGL path now treats the full depth texture as the canonical backing
store. It flushes the outgoing compatible renderbuffer into that texture and
populates the incoming compatible renderbuffer from it. The copies use
WineD3D's cached depth-only FBOs, avoiding per-switch FBO allocation.

The focused tests passed with no todo results, failures, or skips in both
Emscripten modes:

- D3D8, 174 assertions:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-203628-270668`
  and
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-203708-501415`
- D3D9, 93 assertions:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-203417-581363`
  and
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-203512-914791`

The complete single-threaded non-JIT visual groups also passed:

- D3D8: 20,852 assertions, 17 todo results, 0 failures, and 14 skips in
  464.250 seconds:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-204605-903867`
- D3D9: 25,715 assertions, 40 todo results, 0 failures, and 45 skips in
  629.359 seconds:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260731-204605-901868`

The final packaged inputs passed the exact browser `stateblock` baselines at
`20260731-210129-121616` and `20260731-210129-132125`. The same executables
passed the exact native Wine controls at `20260731-210241-152288` and
`20260731-210241-169060` under `/home/james/.cache/boxedwine/wineTests/runs`.

Final artifact identities:

- `wined3d.dll` (3,982,509 bytes):
  `ac9b5b618e4bc16cdda2823fd19c4114d743176594834290943708322d1a78ae`
- `boxedwine.3.zip` and `TinyCore15Wine11.0-v10-candidate.zip`
  (157,980,639 bytes):
  `20808d47d94be5165a47c26dabb5c673009833bc4561c50b86d0168696891b96`
- `boxedwine.gdi.3.zip` (157,980,759 bytes):
  `b9d9a302425ba7ca0c71829f9b06c83a665f33e12c6cbf94302ed7be1c7de717`
- `d3d8_test.exe`:
  `e396818a5aa5ab375faa22de9e8bdf4d85f9faf310e44dfa86de095c08e5b5d1`
- `d3d9_test.exe`:
  `34bb4b838638d609c735c31029a737646c48755b71a4911431d5db9bad7fbb76`
- `wine_tests_v6.zip` (11,989,560 bytes):
  `e73c6f9212bad82893411686ce1704b585f0c03a970a2ce87d332842cc6eb01c`
- WebGL divergence manifest:
  `5e33b3c580dd1647f69138858eb888049c966d49f66c84a0323f53749938b3c5`

The upload-ready artifacts and validation sidecars are in
`/home/james/webgl/boxedwine-webgl-depth-sync-build-20260731/candidates`.
The v10 base filesystem is unchanged because it intentionally contains no
Wine/WebGL DLL payload.

## D3DX9 baseline

Run the complete validated D3DX9 set with:

```powershell
python tools/testing/wine/runWineTests.py `
  --d3dx9-group asm `
  --d3dx9-group core `
  --d3dx9-group effect `
  --d3dx9-group line `
  --d3dx9-group math `
  --d3dx9-group mesh `
  --d3dx9-group shader `
  --d3dx9-group surface `
  --d3dx9-group texture `
  --d3dx9-group volume `
  --d3dx9-group xfile `
  --graphics-filesystem "$env:APPDATA\Boxedwine\FileSystems2\boxedwine.3.zip"
```

The July 29, 2026 visible-Chrome baseline uses `boxedwine.3.zip` SHA-256
`5bec857d928fbf3c9d570a61d91c2f4983e283d3f11ca986031d08e2aee8b699`:

| Group | Assertions | Todo | Failures | Skipped | Duration |
| --- | ---: | ---: | ---: | ---: | ---: |
| `asm` | 40 | 3 | 0 | 0 | 13.032 s |
| `core` | 1,485 | 99 | 0 | 0 | 19.047 s |
| `effect` | 234,068 | 60 | 0 | 0 | 17.047 s |
| `line` | 23 | 0 | 0 | 0 | 13.063 s |
| `math` | 32,509 | 0 | 1 accepted | 0 | 14.079 s |
| `mesh` | 132,301 | 9 | 0 | 0 | 26.016 s |
| `shader` | 5,734,482 | 0 | 0 | 0 | 21.578 s |
| `surface` | 3,396 | 136 | 0 | 1 | 22.062 s |
| `texture` | 461,276 | 56 | 0 | 0 | 26.078 s |
| `volume` | 263,237 | 23 | 0 | 0 | 16.094 s |
| `xfile` | 42 | 0 | 0 | 0 | 13.047 s |

The `math` result is accepted only when its single failure occurs at exactly
`math.c:1557`; it reproduces with the same PE32 Wine D3DX DLL on Windows. The
previously accepted `math.c:4559` RGB565 coefficient discrepancy no longer
reproduces with the current DLL/runtime and was removed from the policy. Any
different identity or failure count fails the run.

The first `surface` run exposed a one-ULP `D3DFMT_CxV8U8` conversion failure
at `surface.c:3514`. Wine sets the x87 precision control to single precision
when creating the D3D9 device, but BoxedWine's double-backed interpreter and
JIT arithmetic previously retained a double-precision intermediate. BoxedWine
now rounds x87 add, subtract, multiply, divide, and square-root results when
the control word requests single precision. The exact surface assertion also
passes when the same PE32 test and Wine D3DX DLL run directly on Windows.

The first `effect` run found five BoxedWine x87 defects: `FRNDINT` converted
large integral results through `S64`, and interpreter/JIT `FCHS` lost the sign
of zero. Preserving the rounded double directly and flipping the x87 sign bit
returns the group to zero failures. The native x64 fast suite passes all 756
tests after the fix.

The first `mesh` run stalled while Wine handled an unsupported animated X-file.
Its error cleanup released the caller's untouched sentinel animation-controller
pointer. Initializing that output to `NULL` before any fallible work removes
the hang. Restoring Wine's existing `D3DXMESHOPT_COMPACT` and
`D3DXMESHOPT_ATTRSORT` implementations also removed 131 follow-on mesh
failures; no mesh failure is accepted.

Current run artifacts:

- `core`, `shader`, `surface`, and `texture`:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-150449-967534`
- final accepted-policy `math` proof:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-151215-448477`
- `asm`, `line`, `volume`, and `xfile`:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-150325-138130`
- `effect`:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-150237-155518`
- `mesh`:
  `C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-150159-973431`

The packaged `d3dx9_43_test.exe` is PE32/i386 with SHA-256
`a2c3dfa3c1c0aabeaa5d0a9961ad16f2066574522041caf120046b8a225e96a8`.
The packaged WebGL `d3dx9_36.dll` and `d3dx9_43.dll` hashes are
`832b447b03d7ee8c8a9cd01871dea7286eefcd4f7b7e3337cf9f3f15bc83d8a3`
and
`4efb7a5554e3fb938b09a6367f414fe223014c883b26352a38daae183415d436`,
respectively.

## D3DXOF baseline

Run Wine's D3DXOF group with:

```powershell
python tools/testing/wine/runWineTests.py `
  --d3dxof-group d3dxof `
  --graphics-filesystem "$env:APPDATA\Boxedwine\FileSystems2\boxedwine.3.zip"
```

The July 29, 2026 visible-Chrome baseline completed 192 assertions with
0 todo results, 0 failures, and 0 skips in 8.922 seconds. No D3DXOF failures
are accepted by the runner.

The packaged `d3dxof_test.exe` is PE32/i386 with SHA-256
`2327cf9140c0b2e891fd93ae1eb9a352631072edaf8cad50eb2881fb01989811`.
Run artifacts are retained at:
`C:\Users\james\.cache\boxedwine\wineTests\runs\20260729-135543-617471`.

## Development checks

`tests/d3d9_concurrent_context_probe.c` and
`tests/d3d9_late_context_probe.c` exercise overlapping WineD3D contexts. Build
each with `i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror SOURCE -o probe.exe
-ld3d9`, then run it in a fresh OpenGL automation phase with `VERSION=3` and
`DONE`. Require the numeric summary and successful phase shutdown; the
recorder's exit code alone does not check the probe's assertions.

The concurrent probe must report 4,766 checks, zero failures, both workers
completing 64 rounds and 512 copies. The late-context probe must report 4,878
checks and zero failures across its immediate-vertex and vertex-buffer phases.
Each phase completes 64 rounds and 260 copies while a second context remains
idle, then shuts that context down.

Test MT and MTJIT with `BOXEDWINE_WEBGL_THREAD_CANVAS=0` as well as the default
canvas mode. Main-canvas GL calls from multiple guest threads share the UI
thread's current WebGL binding. A different guest can clear or replace that
binding between calls, so the dispatcher restores the calling guest's context
before drawing, readback or swap. Binding and lifetime controls remain callable
without restoring a context, including one already destroyed. Worker-owned
contexts retain their direct dispatch path.

Both unchanged probes previously crashed in main-canvas MT with an undefined
`bindFramebuffer` context. They pass after the restore fix on MT/MTJIT main
canvas and all four default browser modes (12 cases). This also preserves the
existing cooperative-thread restore in ST/JIT. Original 3DMark05 exposed the
same class of failure as an undefined `createTexture` context during startup;
full original-demo qualification with the fix is tracked separately.

`glContextShutdown.c` is a focused browser teardown regression. Build its
32-bit Windows executable with MinGW:

```sh
i686-w64-mingw32-gcc -O2 tools/testing/wine/glContextShutdown.c -o glContextShutdown.exe -lopengl32 -lgdi32
```

Run it under Wine in an OpenGL browser automation phase with a recording
containing `VERSION=3` and `DONE`. Check both its `two live contexts` output
and the phase result: exit code 111, no browser errors, and successful
filesystem synchronization. The output alone does not test backend shutdown.
Before the fix, the JIT runtime reached the output and then aborted in the
second `GL.deleteContext` call during `KOpenGLSdl` destruction. The focused
probe passes on ST, MT, JIT and MTJIT after context-handle deduplication.

World of Goo exposed a separate MT presentation/input issue: WineD3D's
hidden helper context became the input window between a button press and
release. Browser GL windows now become visible on swap, so binding or
flushing a helper does not select it for presentation. Full original-demo
install/play/exit recordings passed Win32, Win64 and all four browser targets
without retries after this change and the shutdown fix. These recordings
also allow one second for hover feedback before pressing a button.

`glDrawableResize.c` checks a current GL drawable growing from 640x480 to
800x600 and shrinking again without another `wglMakeCurrent`. Build it with
the same MinGW command, substituting its source/output names. Check for
`GL resize probe: PASS resized without rebinding` as well as successful
automation shutdown; `DONE` alone does not check the program's assertions.
The probe reads the newly exposed corner after the next swap synchronizes
the drawable size. MTJIT failed the growing-drawable check before the fix;
all four browser targets pass afterward. Diablo II reproduced the same bug:
its viewport and requested frame were 800x600 while the worker-owned canvas
remained 640x480. Resizing that canvas on its owning thread at swap fixes
the clipped frame. Its original installer and gameplay recording passed
Win32, Win64, ST, MT, JIT and MTJIT without retries with this change.

```powershell
python -m unittest tools/testing/wine/tests/test_run_wine_graphics_tests.py -v
python -m unittest tools/testing/wine/tests/test_run_wine_graphics_integration.py -v
python -m py_compile tools/testing/wine/wineGraphicsBrowser.py
```
