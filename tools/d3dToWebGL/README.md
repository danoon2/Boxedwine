# Wine 11 DirectX-to-WebGL patch series

The current filesystem release source series is pinned by
[`webgl-test-divergences-v63.json`](../testing/wine/webgl-test-divergences-v63.json).
It contains 85 production patches and one separate Wine graphics-test adaptation.
The [v63 inventory](../testing/wine/webgl-patch-inventory-v63.json) records the ordered
patches and hashes. Existing Wine test expectations are unchanged.

Filesystem revision 56 adds [D3D7 vertex storage selection](webgl-ddraw-vertex-storage-against-wine-11.0.patch)
after the v62 active-light reset fix. It supersedes the earlier all-CPU VB policy:
software-processed and pretransformed vertices use CPU submission, while hardware
T&L vertices retain GPU buffers and indexed-draw caching. Managed storage keeps
their lock allocation alive without uploading every draw. Existing screen-extents
handling is preserved. Both packaged variants pass the 3,641-check lifetime matrix
in ST, JIT, MT and MT JIT, plus native Win32/x64 using regular Wine. See the
[native comparison and regression](../testing/wine/GRAPHICS_README.md#directdraw-vertex-buffer-lifetime-regression).

Published source series [v61](../testing/wine/webgl-test-divergences-v61.json)
and its [inventory](../testing/wine/webgl-patch-inventory-v61.json) add
[active clip-plane variants](webgl-active-clip-planes-against-wine-11.0.patch).
Wine previously emitted all eight clip distances whenever any plane was enabled.
On ARM Linux's ANGLE/Mesa backend, those scalar array elements plus ten shader
varyings failed to link, leaving 3DMark05's Canyon water black. WebGL vertex
shaders now emit only enabled planes, with the mask included in both fixed-function
and programmable shader cache keys. Uniform locations are queried individually
because inactive array elements can be optimized out. Capabilities and native
clip-output generation are unchanged.

The expanded [rendering probe](../testing/wine/tests/d3d9_clip_distances_repro.c)
checks 54 draws and 1,655 assertions, including shader model 3 varying pressure,
hardware/software vertex processing, changing nonzero masks, and sparse plane 5.
It passes all four browser modes on Windows and ARM Linux. The old DLL fails
176 assertions on ARM in the same probe. A disabled-extension control passes
on Windows. Evidence is in `tmp/catalog-automation/qualification73/clip73-arm`
and `clip73-local`. Published filesystem 53 passes the packaged probe on
Windows, Linux x64, Mac and ARM Linux in all four modes with both full/web ZIPs.
Seventeen final packaged 3DMark05 runs pass as recorded in
`tmp/filesystem-v53-release`; full Jenkins qualification follows the new pins.
Previously published filesystem 52 retains v60.

Source series [v60](../testing/wine/webgl-test-divergences-v60.json), with its
[inventory](../testing/wine/webgl-patch-inventory-v60.json), adds conditional
[user clip distances](webgl-clip-cull-distance-against-wine-11.0.patch). It is
published in filesystem revision 52; revision 50 retains v59. Boxedwine enables
`WEBGL_clip_cull_distance` only when the current browser context supports it and
the extension filter permits it. Wine then
uses its existing clip-plane uniforms and shader output with the extension's
`GL_ANGLE_clip_cull_distance` directive. Without support, Wine retains zero
advertised planes and rejects unsupported Get/SetClipPlane calls.

The original 24-draw [rendering regression](../testing/wine/tests/d3d9_clip_distances_repro.c)
passed 725 checks on native Win32/x64 and all four browser
targets. It covers fixed-function and VS 2.0 shaders with hardware/software
vertex processing, two planes, reversed/updated equations, and disable/re-enable
transitions. The old browser runtime/filesystem fails the required capability
check. The existing [API probe](../testing/wine/tests/d3d9_clip_planes_repro.c)
also passes with support enabled and with it absent or explicitly filtered.
No Wine test expectations or demo files are changed. Source and test evidence
is retained in `tmp/catalog-automation/qualification69/clip69-*-proof.json`.

3DMark05's generic minimum-hardware warning also checks user clip planes;
its rejection did not mean that shader model 2.0 was unavailable. The conditional
implementation allows its original image-quality scenes to render in the
browser. Full demo and release qualification remain separate from these probes.
See the [WebGL extension specification](https://registry.khronos.org/webgl/extensions/WEBGL_clip_cull_distance/).

Filesystem revision 50 adds
[framebuffer color readback](webgl-framebuffer-readback-against-wine-11.0.patch).
It reuses the texture-download conversion for framebuffer downloads, fixing
red/blue reversal in 3DMark2001 SE's original image-quality output. Conversion
preserves the destination row pitch and runs before row flipping or buffer copies.
All eight WebGL DLLs were rebuilt; only `C:/webgl/wined3d.dll` changes from 49.
Both archives are published at `/v2/50/`. Threaded browser presentation also needs
engine commit `5d15301fd` or later to retain framebuffer pixels after presentation.
The [60-check probe](../buildWine/probes/d3d8-framebuffer-readback.c) covers back and
front buffers, presentation, and odd-sized 32-bit and RGB565 render targets.

Filesystem revision 48 uses source series v58, which updates the existing
[RGB565 upload](webgl-rgb565-upload-scaling-against-wine-11.0.patch) and
[color readback](webgl-color-readback-loops-against-wine-11.0.patch) patches
in place to retain packed RGB565 transfers.
Matching RGB565 uploads retain their 16-bit layout. Readback uses that layout
only when the bound framebuffer advertises RGB/UNSIGNED_SHORT_5_6_5 as its
implementation read pair; otherwise the existing conversion remains active.
Other destination formats retain the upload conversion path. Row padding,
partial updates and nonzero mip levels are covered by the
[transfer probe](../testing/wine/tests/webgl_rgb565_probe.md).
The [v58 manifest](../testing/wine/webgl-test-divergences-v58.json) and
[inventory](../testing/wine/webgl-patch-inventory-v58.json) pin the same 80
production patches with updated hashes and the same Wine test adaptation.
Recover previous patch contents and their matching manifests from Git when
reproducing an older source series. Both full and web revision 48 archives
remain published at `/v2/48/`. Revision 49 at `/v2/49/` preserves all eight
WebGL DLLs byte-for-byte and
applies the vertex-buffer lifetime fix to regular Wine DirectDraw too.
MechCommander 2 also needs the engine presentation fix in `39a6f6599` or later
and `BOXEDWINE_WEBGL_THREAD_CANVAS=0`.

Filesystem revision 44 adds
[legacy Direct3D screen extents](webgl-ddraw-extents-against-wine-11.0.patch),
fixing Force Commander unit picking and move orders above selected troops.
It carries the same fix as regular Wine's `wine11_ddraw_extents.patch`, rebased
around the existing WebGL vertex-upload helper. The v56 CPU vertex-buffer
lifetime fix is retained. All eight DLLs were rebuilt; only `C:/webgl/ddraw.dll`
changes from v43. The tested archives, validation outputs and publication
receipts are in `tmp/filesystem-v44-release`. Both ZIPs are published at `/v2/44/`,
and their versioned URLs remain available. Filesystem revisions 45 and 46 retain
all eight DLLs byte-for-byte. They update the regular Wine X11 driver for
captured mouse input and the helper's message-queue handoff, respectively.
Those historical archives remain available at their versioned URLs.

Filesystem revision 43 remains available at `/v2/43/`. It adds
[WebGL DirectDraw CPU vertex buffers](webgl-ddraw-vertex-buffer-sysmem-against-wine-11.0.patch)
to fix Links 2003 Quick Start. The existing CPU path preserves retained Lock
pointers and uploads subsequent writes on each draw. Normal buffer and device
cleanup still owns the allocations. All eight DLLs were rebuilt; only
`C:/webgl/ddraw.dll` differs from revision 42. Both ZIPs also update `version.txt`
and `changes.txt`; all other contents and metadata are preserved. See the
[regression checks](../testing/wine/GRAPHICS_README.md#directdraw-vertex-buffer-lifetime-regression).

Filesystem revision 42 packages v55, including the v54 vertex uniform cache and
the shared fog uniform linking fix. Vertex and fragment shaders now declare
`ffp_fog` using the same named `wined3d_ffp_fog` structure. Anonymous structures
could fail to link when both stages used fog. All eight WebGL DLLs are rebuilt;
only `C:/webgl/wined3d.dll` differs from filesystem 41. Every other runtime file
and prefix setting is retained. The historical full and web archives remain
available at `/v2/42/`.

Filesystem revision 35 adds 16-bit RGB565 modes to the WebGL renderer's existing
32-bit list. Boxedwine's XRandR emulation owns the resolutions; Wine's X11 driver
adds color-depth variants. The WebGL WineD3D filter accepts 16 and 32 bits while
retaining its exclusion of paletted modes. GDI is unchanged. The desktop still
starts at 32-bit, and a 16-bit backbuffer does not change its depth.
See [the mode-switch probe](../testing/wine/tests/webgl_display_modes_probe.md),
[release DLL pins](../buildWine/webgl_filesystems.json), and
[filesystem changelog](../buildWine/changes_wine11_web.txt).

Revision 34 introduced enumeration of the XRandR resolution list and required a
matching engine update. Revision 35 uses that existing engine; only the separate
WebGL WineD3D DLL is rebuilt. Historical filesystem manifests and hashes are
retained in Git history; the current manifest is updated in place.

Source series v54 ([`webgl-test-divergences-v54.json`](../testing/wine/webgl-test-divergences-v54.json),
[inventory](../testing/wine/webgl-patch-inventory-v54.json)) adds production patch 78,
[FFP vertex uniform cache](webgl-ffp-vs-uniform-cache-against-wine-11.0.patch).
It is included in filesystem 42's v55 source series; published filesystem 41
retains the v53 DLLs.
WineD3D re-uploads a fixed-function uniform group whenever the context marks it
dirty, but that mask is per context and uniform values belong to each linked GLSL
program. A program therefore received values it already held before nearly every
draw: in 3DMark2001 SE Game 1, about 97,000 light, 14,000 texture-matrix and 7,000
material uniform sets per second, almost all unchanged. Patch 71 removes repeated
data from the push-constant buffers, but not these per-program uploads. Each
program now keeps the lights and their types, light ambient, texture matrices,
material and projection it was last given, and skips identical uploads in the
WebGL profile. A slot reused for a light of another type is reloaded, and the
copies are invalidated when a program entry is created.

Measured with the single-threaded Jit build and only `drive_c/webgl/wined3d.dll`
swapped: the v53 source with and without patch 78, both rebuilt from the same tree.

| Test | v53 | v54 |
| --- | --- | --- |
| 3DMark2001 SE Game 1 (1024x768), frames per second in four consecutive 5 s windows | 26.0, 42.6, 33.8, 36.9 | 28.6, 46.0, 37.4, 40.4 (+8 to +11%) |
| Guest OpenGL calls per second in the same windows | 141,000 to 196,000 | 75,000 to 108,000 |

D3D8 and D3D9 `visual`, `device` and `stateblock`, and DirectDraw `ddraw1`,
`ddraw2`, `ddraw4`, `ddraw7`, `d3d` and `visual`, give identical counts and
identical failing assertions with both DLLs in the ST Jit and MT Jit builds. This
holds both with the November 2 test executables and with test executables built
from v53 with `webgl-tests-p8-copy-against-wine-11.0.patch`.

Versions 2 through 52 retain earlier build and test selections for reproducing historical
results. Their test patches are alternatives, not incremental layers: apply
only the test patch named by the selected manifest.

Filesystem revision 27 adds extended software/mixed vertex float constants and
the pre-Vista A8 render-target fallback used by The Sims 2. Patch 74 adapts the
native SWVP implementation to WebGL and sizes the constant deduplication cache
for the full register bank; patch 75 shares the native A8 policy. The expanded
SWVP probe covers restoring a low constant after an update spanning the old
256-register boundary. Wine test expectations are unchanged. Both packages
include rebuilt dependent DLLs, pinned by
`webgl_filesystems_v27.json` (in Git history).
See the [filesystem changelog](../buildWine/changes_wine11.txt) for the release history.
The web engine must also advertise the core WebGL 2 uniform-buffer capability
as `GL_ARB_uniform_buffer_object`. This branch adds that name; older deployed
engines report desktop OpenGL 3.0 without it and cannot execute the extended
constant path. Deploy rebuilt browser modes alongside the new filesystem.

Patches 71 to 73 reduce per-draw WebGL overhead in WineD3D; the other DLLs
were unchanged in that update. Filesystem revision 26 selected them, pinned by
`webgl_filesystems_v26.json` (in Git history). Both
v26 archives contain a clean rebuild of all eight WebGL DLLs plus revision
25's DirectSound backport. The historical manifest pins their DLL and archive hashes.
These patches were first measured
as binary patches of the v47 `wined3d.dll`, then retested with this branch's
November 2 candidate (then numbered v25) and the single-threaded Jit build. Each A/B test
changed only `wined3d.dll`: the v50 DLL against the same source built without
these three patches, which is v49.

- [Push-constant dedup](webgl-ffp-push-constant-dedup-against-wine-11.0.patch)
  keeps a copy of what was last pushed to each constant buffer and drops or
  trims pushes that change nothing. On v47 about 88% of uploaded uniform floats
  were unchanged; uniform data reaching WebGL fell from about 35,500 to 16,300
  floats per frame. Only the immediate context compares, because deferred
  contexts replay later.
- [Vertex-array unload](webgl-vertex-attrib-unload-against-wine-11.0.patch)
  restores the upstream check so that only arrays the context marks as
  enabled are disabled, instead of every unused array on every draw: about
  920 `disableVertexAttribArray` calls per frame fell to 4 to 12. A version
  that also marked every array enabled after each present stopped the next
  draw from enabling the arrays it used, and drew nothing.
- [Streaming buffer size](webgl-streaming-buffer-size-against-wine-11.0.patch)
  replaces the 16 MB WebGL minimum with 256 KB. Chrome charges a
  `bufferSubData` into a buffer that a queued draw still uses in proportion to
  the whole buffer, about 0.9 ms at 16 MB and 0.02 ms at 256 KB, and every
  `DrawPrimitiveUP` draw streams through this buffer.

Results with the November 2 candidate (before merging the DirectSound changes):

| Test | v49 | v50 |
| --- | --- | --- |
| 3DMark2001 SE, frames in the first 150 s after Benchmark (two runs each) | 4,913 and 5,040 | 5,808 and 5,222 (+10.8%) |
| MechWarrior 3 demo, frames per second in a mission | 4.3 and 4.4 | 31.0 |

In 3DMark the first two patches account for the gain; it barely uses
`DrawPrimitiveUP`. Between runs the frame count varied by up to about 10%. In
MechWarrior 3 the streaming buffer accounts for nearly all of it, matching the
binary-patch result on v47 (4.4 to 29.4).

MechWarrior 3 also locks its 16-bit back buffer every frame. Chrome reads
16-bit render targets back slowly, about 7 ms for 640x480, so Boxedwine now
reads them through an RGBA8 blit (`source/opengl/glcommon.cpp`). Switching
that off within the same v50 mission took each readback from about 2 ms to
about 9 ms and the frame rate from 32.4 to 26.3 and from 44.9 to 28.2.

Patch 70, [Q8W8V8U8 textures](webgl-q8w8v8u8-texture-against-wine-11.0.patch),
enables the signed normal-map format required by 3DMark2001 SE Nature. It maps
the four signed bytes directly to `RGBA8_SNORM` / `RGBA` / `BYTE`, removing
the desktop BGRA conversion and UNORM shader correction for this format.
Signed texture sampling and filtering are core
[WebGL 2 capabilities](https://www.khronos.org/files/webgl20-reference-guide.pdf);
render-target, sRGB and automatic mipmap capabilities remain disabled.
The change is confined to WebGL WineD3D; other formats and native Wine keep
their existing behavior. Filesystem revision 26 retains this normal-map fix
and the DirectSound SSE backport while adding the v50 performance patches.
Revision 26's archive and DLL identities are retained in
`webgl_filesystems_v26.json` (in Git history).

The [signed-texture probe](../testing/wine/tests/d3d9_q8w8v8u8_probe.c) checks
all four channels across the signed-byte range, partial rectangle updates,
explicit mip levels, linear filtering, pixel shader 1.1 and direct GLSL
fixed-function sampling. A clean v49 DLL passed 20,572 checks over 5,120
pixels. The prior DLL fails the first format support query with
`D3DERR_NOTAVAILABLE`. Nature completed at 32.5 FPS at 640x480, 16-bit color
and textures, with no bump-normal error or browser GL errors. See the
[validation record](../testing/wine/q8w8v8u8-validation-20261030.json) for build
identities, the failing control and test scope.

Patch 69, [direct GLSL FFP generation](webgl-direct-glsl-ffp-against-wine-11.0.patch),
stops forcing the WebGL fixed-function pipeline through Wine's guest HLSL
compiler. It uses WineD3D's existing GLSL generator by default and honors the
`ffp_hlsl` setting for an explicit HLSL opt-in, matching the desktop OpenGL
default. Only the separately built `wined3d.dll` needs rebuilding. The v48
source series has not yet been packaged into a published filesystem.

The local direct-GLSL prototype passed 3,117 alpha-test checks and 2,236
texture-coordinate generation checks (96 cases). A 144-case lighting/fog
comparison matched all 432 sampled pixels against HLSL. In the user's Car
Chase comparison, the largest gap after loading fell from 2.544 to 0.427
seconds, with no gaps over 0.5 seconds in the roughly 24.3-second compared
span; the user confirmed correct rendering. These are presentation intervals,
not 3DMark-reported FPS. The prototype forced `ffp_hlsl=false` and included
timing instrumentation and earlier compiler/cache experiments; patch 69
contains only the route selection and preserves the configuration opt-in.
This focused coverage does not replace a full graphics-suite qualification.

Filesystems 20 through 23 select v47. Patch 68 adds partial stream-output varyings alongside
rasterizer outputs, matching the main WineD3D tarp fix. It changes the separately
built `wined3d.dll`; the other seven DLLs retain their previous identities.
WebGL geometry-shader and stream-output capability limits remain unchanged.
Those historical DLLs and archives are pinned by
`webgl_filesystems_v23.json` (in Git history).
Filesystem 21 changes Wine mountmgr media handling. Filesystem 22 adds Win16
CD-ROM read-only opens and 8-bit palette/cursor fixes. Filesystem 23 adds Win16 CopyRect fault recovery. All retain the eight v20 WebGL DLL hashes.

Filesystems 18 and 19 select v46. Patches 66 and 67 add the shared WineD3D stream-output
overflow query and DXGI fullscreen activation fixes used by 3DMark Vantage.
Overflow queries remain conditional on host OpenGL support; WebGL does not gain
that capability. Wine test policy is unchanged. Those historical DLLs and archives
are pinned by `webgl_filesystems_v19.json` (in Git history).
Revision 19 changes the shared Wine shader compiler used by the PE D3DX DLLs;
the separate PE DLLs retain their v18 hashes.

The published v11 filesystem is pinned to v41. Its September 19 download
matches the candidate used for the focused regression checks; see
[the validation and upload record](../testing/wine/graphics-review-fixes-20260919.json).
The version 15 full and web filesystems select v43, adding RGB565 SSE2 upload
conversion, fog/projection constant caches and immediate map/unmap dispatch.
Their separately built PE32 `C:/webgl/wined3d.dll` is pinned by
`webgl_filesystems_v16.json` (in Git history).
Regular Wine carries the fog/projection and immediate-map counterparts through
`wine_builds.json`; RGB565 expansion is specific to the WebGL upload path.

Filesystem 17 selects v45. Production patches 60 through 65 fix 3DMark06's
static HLSL helpers, constant disassembly/reassembly, folding passes, loop
unrolling, legacy constant `pow`, and `texCUBElod`, respectively. The same
patches rebuild regular Wine and the separate PE D3DX DLLs, which use Wine's
shared builtin compiler modules. The assembler
lexer change belongs to the production series; its Wine unit-test additions
are retained separately in `wine11_shader_disassembly_constants_tests.patch`.
The DLL and archive identities are pinned by
`webgl_filesystems_v17.json` (in Git history).
These compiler fixes apply independently of the rendering backend; they do not
enable Vulkan. The [Wine build configuration](../buildWine/wine_builds.json)
records the ordered compiler patches.

The RGB565 upload optimization is
[`webgl-rgb565-upload-scaling-against-wine-11.0.patch`](webgl-rgb565-upload-scaling-against-wine-11.0.patch).
It is patch 56 in the v43 production series. It expands eight RGB565 pixels at a time
with SSE2, preserves exact rounded channel values, and uses scalar conversion
for remaining pixels and builds without SSE2. The compiled PE32 row function
passed all 65,536 input colours plus alignment, tail and row-guard checks in
Boxedwine's single-threaded Wasm JIT. Alternating local benchmarks measured
about 2.0–5.2 times the original conversion throughput for 32–4096-pixel rows;
these are CPU conversion timings, not MW3 frame-rate measurements.

The fog-uniform optimization is
[`webgl-fog-uniform-cache-against-wine-11.0.patch`](webgl-fog-uniform-cache-against-wine-11.0.patch).
It is patch 57 in the v43 production series. In WebGL
mode it remembers all seven fog floats per linked program and skips uploads
only when their bits match. New programs start with an invalid cache. Focused
helper checks cover every component, program switching and recreation, signed
zero, NaN payloads and native-mode behavior. MW3 rendered correctly in the
browser capture and the measured Uniform1f/Uniform4fv calls fell from about
five per draw to one. The observed frame rate rose from 7.59 to 9.56 swaps/s,
but draw counts per frame differed, so this is not a controlled speedup result.

The projection-constant optimization is
[`webgl-projection-constant-cache-against-wine-11.0.patch`](webgl-projection-constant-cache-against-wine-11.0.patch).
It is patch 58 in the v43 production series.
DirectDraw surface synchronization repeatedly invalidates the projection used
for pretransformed vertices. In WebGL mode this patch compares the complete
matrix before queuing a constant-buffer copy and shader invalidation. Both
normal and pretransformed projection updates share the cache; reset and full
state invalidation clear it, including DirectDraw device switches. Focused
helper checks cover first uploads, allocation retry, every component, exact
float bits, matrix changes, invalidation and native-mode behavior. MW3 rendered
correctly during stationary and active browser captures. With fog caching
already enabled, measured Uniform1f/Uniform4fv calls per draw fell by 96.6%
and 92.0%, respectively. Stationary presentation rose from 9.66 to 10.89
swaps/s in one pair of runs; diagnostic overhead and differences in workload
prevent treating this as a controlled whole-game speedup. The separate
constant dirty-range rounding issue is not changed by this patch.

The map/unmap dispatch optimization is
[`webgl-direct-map-dispatch-against-wine-11.0.patch`](webgl-direct-map-dispatch-against-wine-11.0.patch).
It is patch 59 in the v43 production series. Immediate WebGL contexts call the resource map/unmap callbacks
directly after the existing upload-buffer and synchronization handling.
Other contexts retain command dispatch. The compiled PE32 code passed 77
focused checks per run under the single-threaded Wasm JIT, including nested
commands, failure returns, pitches, upload addresses and idle-wait ordering.
Six alternating benchmark processes measured about 0.45 microseconds less
dispatch overhead per NOOVERWRITE map/unmap pair (1.03 to 0.59 microseconds).
Resource callbacks were test substitutes, so this does not establish full
mapping cost or a game frame-rate gain. The user reported correct MW3 rendering
during the Chrome gameplay check.

Production patch replay and test-policy validation establish reproducibility,
not graphics conformance. The standalone probes in `tools/testing/wine/tests/`
cover context transitions, copies, packed formats, capabilities, D3DX behavior,
mapped buffers and shader-failure recovery. The browser harness runs those
probes and Wine's graphics tests against the selected runtime and filesystem.

## Production patch order

The first ten layers provide the original WebGL implementation:

Apply these patches, in order, to the official Wine 11 source commit
`db11d0fe6a169c457e23d007e20404643d067aa8`:

1. `webgl-build-config-against-wine-11.0.patch`
   adds the reproducible PE32 build script and guide, defines the centralized
   WineD3D WebGL settings, reads `webgl` / `webgl_glsl_es` from
   `WINE_D3D_CONFIG`, and centralizes WineD3D profiling enablement, timing,
   buckets, and aggregate reporting.
2. `webgl-adapter-context-caps-against-wine-11.0.patch`
   contains OpenGL adapter initialization, extension/capability filtering,
   WebGL context state initialization, logical display-mode handling,
   synthetic browser-output behavior, and the desktop framebuffer-sRGB
   capability clamp used by the WebGL clear fallback.
3. `webgl-shader-generation-glsl-es-against-wine-11.0.patch`
   contains D3D8/D3DX shader-semantic handling, fixed-function fog shader
   generation, GLSL ES 3.00 source and interface generation, shader compile
   keys, and WebGL shader-stage capability limits.
4. `webgl-texture-formats-transfers-against-wine-11.0.patch`
   contains WebGL texture-format mapping and capability clamps, D3D9 managed
   texture and mipmap handling, texture storage/upload/download, compressed
   sysmem preservation, CPU format conversion, and framebuffer readback.
5. `webgl-blitter-batching-against-wine-11.0.patch`
   contains the GLSL blitter programs, WebGL palette handling, GPU blit
   routing, command-stream blits, batched shaded-quad submission, and batch
   flush rules.
6. `webgl-directdraw-runtime-presentation-against-wine-11.0.patch`
   contains centralized DirectDraw WebGL configuration detection, front-buffer
   batching and presentation, overlay composition and z-order, clipper state,
   GPU-aware blit paths, profiling, and legacy Direct3D 1-7 compatibility
   fixes implemented by `ddraw.dll`.
7. `webgl-d3dx9-assets-compatibility-against-wine-11.0.patch`
   contains D3DX9 animation-controller support, mesh loading and hierarchy
   handling, tangent/normal/strip generation, sprite/effect/font fixes, image
   metadata handling, and cross-version D3DX9 exports.
8. `webgl-d3dxof-parser-hardening-against-wine-11.0.patch`
   contains bounded template/object-name handling, reduced fixed subobject
   allocation, and parser/object-enumeration cleanup for DirectX `.x` files.
9. `webgl-wined3d-draw-state-query-against-wine-11.0.patch`
   contains buffer mapping and streaming, client-array draw submission,
   fixed-function state adaptation, WebGL query handling, clear fallbacks,
   CPU sRGB conversion for WebGL clears when `D3DRS_SRGBWRITEENABLE` is set,
   sampler state, and texture/renderbuffer resource synchronization.
10. `webgl-d3d8-d3d9-compatibility-diagnostics-against-wine-11.0.patch`
   contains D3D8 system-memory stream iteration cleanup and explicit D3D9
   initialization, device, and output-table failure diagnostics.

Production patches must not modify files below a Wine `dlls/*/tests/`
directory.

## Patch audit map

Each patch has one review boundary and at least one existing test that can
prove its behavior independently of a game:

| Patch | WebGL limitation or responsibility | Smallest current proof |
| --- | --- | --- |
| `build-config` | WebGL must be an explicit runtime mode while desktop Wine keeps its normal defaults; PE32 DLL builds must be reproducible. | Build-script PE/import validation plus the native stable groups with WebGL disabled. |
| `adapter-context-caps` | Browser contexts do not expose desktop WGL initialization, display modes, or the full desktop GL extension set. | D3D8 `device`, D3D9 `d3d9ex` / `device`, and the BoxedWine OpenGL context tests. |
| `shader-generation-glsl-es` | WebGL2 accepts GLSL ES 3.00 and has different fixed-function, fog, interface, and shader-limit rules. | D3D8 `visual`, D3D9 `stateblock` / `visual`, ShadowMap, and PostProcess. |
| `texture-formats-transfers` | WebGL2 restricts texture formats, storage, upload/download, compressed data, and framebuffer readback. | DirectDraw `ddraw7`, D3D9 `visual`, and D3DX9 `surface`, `texture`, and `volume`. |
| `blitter-batching` | WebGL2 requires shader/FBO blits and benefits from batching palette and shaded-quad work without changing ordering. | DirectDraw `dsurface`, `ddraw7`, and `visual`. |
| `directdraw-runtime-presentation` | Browser presentation has no native DirectDraw front buffer, overlay plane, or legacy D3D 1-7 presentation path. | DirectDraw `refcount` followed by `d3d`, `ddraw7`, and `visual`; Tomb Raider 3 and VideoDD cover application behavior. |
| `d3dx9-assets-compatibility` | D3DX9 helpers needed by browser games were incomplete, especially animation, mesh, effect, font, sprite, and image paths. | D3DX9 `core`, `effect`, `mesh`, `surface`, `texture`, and `xfile`. |
| `d3dxof-parser-hardening` | Real-world `.x` files exceed old fixed parser/object assumptions and require safe cleanup. | D3DXOF `d3dxof` plus D3DX9 `xfile` and `mesh`. |
| `wined3d-draw-state-query` | WebGL2 buffer mapping, client arrays, query behavior, clear state, and resource synchronization differ from desktop GL. | D3D8/D3D9 `stateblock`, `device`, and `visual`, plus the BoxedWine OpenGL microtests. |
| `d3d8-d3d9-compatibility-diagnostics` | D3D8 system-memory streams need safe iteration, while D3D9 initialization failures need enough context to diagnose browser-only failures. | D3D8 `device` and D3D9 `device` / `d3d9ex`. |
| `tests` | Wine tests must distinguish intentional WebGL limits from missing emulation and defects without weakening production code. | `webglTestDivergences.py` plus every exact graphics baseline group. |

The July 30, 2026 audit found no unused WebGL helper. The retained feature
marker strings and the controls below are intentional diagnostics or A/B
fallbacks, not demo defaults.


The manifest appends these corrections after production patch 10, in order:

11. `webgl-graphics-correctness-against-wine-11.0.patch`
12. `webgl-clip-plane-state-against-wine-11.0.patch`
13. `webgl-zero-clip-capability-against-wine-11.0.patch`
14. `webgl-depth-range-against-wine-11.0.patch`
15. `webgl-depth-bias-against-wine-11.0.patch`
16. `webgl-depth-copy-against-wine-11.0.patch`
17. `webgl-depth-readback-against-wine-11.0.patch`
18. `webgl-stencil-clear-against-wine-11.0.patch`
19. `webgl-point-size-capability-against-wine-11.0.patch`
20. `webgl-point-sprite-origin-against-wine-11.0.patch`
21. `webgl-context-state-against-wine-11.0.patch`
22. `webgl-presentation-state-against-wine-11.0.patch`
23. `webgl-self-blit-against-wine-11.0.patch`
24. `webgl-alpha-test-outputs-against-wine-11.0.patch`
25. `webgl-context-backend-lifecycle-against-wine-11.0.patch`
26. `webgl-multisample-color-copy-against-wine-11.0.patch`
27. `webgl-shared-context-owner-against-wine-11.0.patch`
28. `webgl-d3dxof-object-limit-against-wine-11.0.patch`
29. `webgl-format-storage-against-wine-11.0.patch`
30. `webgl-rgb10-transfers-against-wine-11.0.patch`
31. `webgl-format-sample-policy-against-wine-11.0.patch`
32. `webgl-float-capabilities-against-wine-11.0.patch`
33. `webgl-ffp-normal-texgen-against-wine-11.0.patch`
34. `webgl-vertex-fog-against-wine-11.0.patch`
35. `webgl-d3dx-tangent-frame-against-wine-11.0.patch`
36. `webgl-d3dx-state-lifecycle-against-wine-11.0.patch`
37. `webgl-d3dx-frame-sphere-against-wine-11.0.patch`
38. `webgl-generated-texcoords-against-wine-11.0.patch`
39. `webgl-ffp-failure-recovery-against-wine-11.0.patch`
40. `webgl-mapped-buffer-uploads-against-wine-11.0.patch`
41. `webgl-glsl-program-failure-against-wine-11.0.patch`
42. `webgl-flat-shading-indices-against-wine-11.0.patch`
43. `webgl-nonindexed-instance-streams-against-wine-11.0.patch`
44. `webgl-legacy-specular-power-against-wine-11.0.patch`
45. `webgl-blitter-failure-against-wine-11.0.patch`
46. `webgl-sample-mask-against-wine-11.0.patch`
47. `webgl-p8-copy-against-wine-11.0.patch`
48. `webgl-frontbuffer-immediate-against-wine-11.0.patch`
49. `webgl-sse-build-against-wine-11.0.patch`
    matches the main Wine build's `-msse2 -march=pentium4 -mfpmath=sse` flags
    while retaining the existing PE32 build configuration and optimization level.
50. `webgl-full-surface-clear-against-wine-11.0.patch`
    avoids reading old pixels before a complete CPU surface clear.
51. `webgl-color-readback-loops-against-wine-11.0.patch`
    uses dedicated conversion loops for common color readback formats.
52. `webgl-lazy-depth-clear-against-wine-11.0.patch`
    defers CPU depth synchronization after the GPU depth clear.
53. `webgl-indexed-draw-boundaries-against-wine-11.0.patch`
    preserves index 65535 for lists as well as strips and fans, including flat
    shading. Negative base vertices are baked into the indices so attribute
    pointers stay within their buffers, including indexed user-pointer draws.
54. `webgl-ddraw-rgb10-masks-against-wine-11.0.patch`
    fixes both DirectDraw B10G10R10A2 mappings: RGB occupy bits 20..29,
    10..19 and 0..9, while alpha occupies bits 30..31.
55. `webgl-gdi-owndc-sysmem-against-wine-11.0.patch`
    keeps the system-memory allocation alive while persistent GDI DCs reference
    it. The independent `tools/buildWine/probes/ddraw-flip.c` regression faults
    after two flips with the old PE DLL when `renderer=gdi` is selected. This
    patch carries the main Wine runtime's lifetime fix into the WebGL build;
    it does not change Wine test policy.

## Runtime controls

- `WINE_D3D_CONFIG=webgl=1,webgl_glsl_es=1` enables the WebGL path. The
  Emscripten launcher sets it explicitly; native Wine leaves it disabled by default.
- Add `ffp_hlsl=1` to `WINE_D3D_CONFIG` to opt back into guest HLSL compilation
  of fixed-function shaders, e.g. `webgl=1,webgl_glsl_es=1,ffp_hlsl=1`.
- `BOXEDWINE_WEBGL_PROFILE=1` enables WineD3D and DirectDraw timing counters.
- `BOXEDWINE_WEBGL_BLTFAST_LOCKS=1` restores the older DirectDraw `BltFast`
  lock path for comparison.
- `BOXEDWINE_WEBGL_FRONTBUFFER_PRESENT_MIN_RECTS=N` overrides the diagnostic
  dirty-rectangle threshold. Unset or empty selects one rectangle, so the last
  update is presented even when the application stops drawing. Explicit zero
  retains the old time/count heuristic, which requires another graphics call.
- `BOXEDWINE_WEBGL_DISABLE_BATCH_BLITS=1` disables GLSL blit batches.
- `BOXEDWINE_WEBGL_DISABLE_MULTISOURCE_BATCH_BLITS=1` retains batching but
  prevents a batch from spanning multiple source textures.

Leave the diagnostic overrides unset for normal operation.

## Validation and application

Run the policy validator from the Boxedwine checkout before applying patches:

```bash
python3 tools/testing/wine/webglTestDivergences.py \
  --manifest tools/testing/wine/webgl-test-divergences-v57.json
```

The validator checks patch hashes, forbids production changes to Wine test
files, rejects non-test files in the complete test adaptation, and requires
every added skip or TODO policy to have a classification. Both Git-format and
plain unified production diffs participate in those checks. The optional
`--inventory-output /tmp/webgl-patch-inventory.json` writes the categorized map.

Use a separate, clean Wine checkout at
`db11d0fe6a169c457e23d007e20404643d067aa8`. From the Boxedwine checkout, apply
the production list in manifest order:

```bash
python3 - /path/to/clean/wine-11.0 <<'PY'
import json
from pathlib import Path
import subprocess
import sys

repo = Path.cwd()
source = Path(sys.argv[1]).resolve()
manifest = json.loads((repo / "tools/testing/wine/webgl-test-divergences-v57.json").read_text())
head = subprocess.check_output(["git", "-C", str(source), "rev-parse", "HEAD"], text=True).strip()
if head != manifest["wine_source_commit"]:
    raise SystemExit("Wine checkout is not at the pinned source commit")
if subprocess.check_output(["git", "-C", str(source), "status", "--porcelain"]):
    raise SystemExit("Use a clean Wine checkout")
for entry in manifest["production_patches"]:
    patch = str(repo / entry["path"])
    subprocess.run(["git", "-C", str(source), "apply", "--check", patch], check=True)
    subprocess.run(["git", "-C", str(source), "apply", patch], check=True)
PY
```

For test builds, apply only
`webgl-tests-p8-copy-against-wine-11.0.patch` after the production series.
The failure-injection patches under `tools/testing/wine/tests/` are separate
diagnostic builds and must not enter production DLLs. Their control variants
target the earlier series identified in their filenames.

The Wine 11 Explorer startup-timeout patch under `tools/buildWine/patches/`
is a separate base-filesystem fix selected by `wine_builds.json`.
For deterministic PE32 output validation and filesystem packaging, see the
existing [`tools/buildWine/README.md`](../buildWine/README.md).

## MechWarrior 3 performance updates

`webgl-lazy-depth-clear-against-wine-11.0.patch` removes the eager CPU depth
clear after DirectDraw has already cleared the GPU surface. The existing
texture-location tracking defers synchronization until a CPU reader needs it.
The clean build was tested on the September 14 SSE WebGL DLL filesystem with
the full-surface-clear and color-readback-loop patches. All three are included
in v40 and the September 15 v11 upload package.

Two alternating gameplay comparisons measured about 8.7% higher throughput,
with one fewer readback per frame. The clean candidate passed 2,118 depth
readback checks and 3,014 stencil checks, plus scheduler wake/idle checks.
The [September 15 packaging record](../testing/wine/graphics-performance-package-20260915.json)
retains the tested archive identity and targeted qualification.
The full Wine graphics matrix remains qualified on v39; v40 adds the targeted
checks above and packaging validation without changing Wine test policy.
