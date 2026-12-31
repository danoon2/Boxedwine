# Boxedwine Wine Filesystem Builder

`build_wine.py` builds a pinned Wine release and packages it into a Boxedwine filesystem zip. It is intended to make repeatable Wine release filesystems, usually for `.0` Wine releases such as `wine-11.0`, while keeping release-specific patches, cherry-picks, and reverts in `wine_builds.json` instead of hard-coding them in the script.

The current supported host environment is Debian or WSL running Debian/Ubuntu-style packages.

For local Wine 11 controller testing, see the [winebus joystick probe](probes/joystick.md).

For a patch release, start with the [filesystem release checklist](RELEASING.md).
It covers both variants, native UI catalog hashes, web/Jenkins pins, automation
bundles, validation, and publication order. Review it before starting builds.

Release history belongs in [changes_wine11.txt](changes_wine11.txt) and
[changes_wine11_web.txt](changes_wine11_web.txt), which are packaged as
`changes.txt`. Update those files for each release; do not create separate
per-release Markdown notes or reports.

## Complete Wine 11 filesystem from WSL

Revision 76 reduces time zone lookups during Wine startup. The
[time zone probe](probes/timezone.c) checks that the Windows environment
and C runtime use the expected time zone.

Revision 75 adds [joystick and gamepad support](probes/joystick.md) through
Wine 11 winebus on native builds. Both variants include the Game Controllers
fixes. Browser builds with the SDL3 controller bridge can use either archive.

On master, native catalogs, automation, Wine tests and web builds use the
numbered archives at `/v2/76/`. The `release/26R2` branch uses `/v2/26R2/`.
Validation records are in `tmp/filesystem-v76-release`.

Revision 72 restores X11 focus after the startup dialog closes in Halo Trial.

Revision 70 fixes music volume control in Rise of Nations and adds
[DirectSound host mixing](#directsound-host-mixing-and-directmusic-volume).

Revision 69 restores music and sound effects in Rise of Nations. The
[DirectMusic fix](#directmusic-adpcm-playback) decodes Microsoft ADPCM
waves with Wine's existing codec before sending them to DirectSound.

Revision 68 fixes the black screen at the Rise of Nations main menu.
[Disconnected DirectShow renderers](#directshow-renderer-windows) no longer
open a window that takes focus from the game. Only `quartz.dll.so`,
`version.txt` and `changes.txt` differ from revision 67.

Revision 67 fixes half-speed speech in Spherejongg, F-22 Raptor and F-16
Multirole Fighter. The [OSS format negotiation fix](#oss-format-negotiation)
lets Wine convert audio to the sample rate supported by the device.
Only `wineoss.so`, `version.txt` and `changes.txt` differ from revision 66.

Revision 66 backports [Wine's MIDI stream cleanup](https://github.com/wine-mirror/wine/commit/0e7224e8522e8dab5aab43c73b94778891c035c8).
When the MIDI output cannot open, Wine must remove the stream from its ID
lookup tree before freeing it. Otherwise F-22 Raptor can crash on a later
music change. The [failed-open probe](probes/midi-stream-open.c) reproduces
the crash on the second call in revision 65. Run it in a fresh prefix and
check for `PASS-64-MIDI-OPENS` in both release variants.

Only `winmm.dll.so`, `version.txt` and `changes.txt` differ from revision 65.
Validation records are in `tmp/filesystem-v66-release`.

Revision 65 fixes a hang when skipping the System Shock 2 intro. Both
variants rebuild the [DirectShow parser and GStreamer backend](#directshow-movie-shutdown).
Only `winegstreamer.dll.so`, `winegstreamer.so`, `version.txt` and `changes.txt`
differ from revision 64. The archives are retained at `/v2/65/`. Build and
validation records are in `tmp/filesystem-v65-release`.

Revision 64 fixes Diablo II's inactive Readme title bar when Video Test closes.
The [foreground caption patch](patches/wine11_win32u_foreground_caption.patch)
updates the caption when a locally active window gains the foreground, without
repeating keyboard focus or window activation. Only `win32u.so`, `version.txt`
and `changes.txt` differ from revision 63 in each variant.
The archives are retained at `/v2/64/`. Build and validation records are in
`tmp/filesystem-v64-release`.

Revision 63 fixes The Real Deal's hidden installer dialog. Both release
configurations rebuild `wineserver` and `winex11.so` from the revised
[stacking patch](patches/wine11_x11_unmanaged_stacking.patch). Only these
binaries, `version.txt` and `changes.txt` differ from revision 62. The initialized
prefixes, update markers, Vulkan configuration and WebGL DLLs are preserved.
The archives are retained at `/v2/63/`. Build and validation
records are in `tmp/filesystem-v63-release`.

Revision 62 introduced the unmanaged X11 stacking fix for SimTower in both
filesystem variants. Only `winex11.so`, `version.txt` and `changes.txt` differ
from revision 61. Its archives remain under `/v2/62/`, with validation records
in `tmp/filesystem-v62-release`.
The engine must include the XQueryTree and sibling-relative ConfigureWindow
support from `17fe782f4` before using this Wine driver.
Both archives pass SimTower installation/gameplay on Linux x64 and in browser
ST, MT, JIT and MT-JIT, plus the 131-check native stacking probe. The full archive
also passes Diablo II and System Shock 2. Smoke, builder, runner, Windows package
and distribution checks pass; the entire multi-platform app suite was not rerun.

Revision 61 made DirectMusic's automatically created
sound object support DirectSound8, preventing Ski Resort Extreme from disabling
all audio after initialization. Music still requires unimplemented DirectMusic
scripting support. Both variants rebuild `dmime.dll.so`; only that module,
`version.txt` and `changes.txt` differ from revision 60. Initialized prefixes,
update markers, ZIP metadata and separate WebGL DLLs are preserved. The native
catalog and automation pins selected that release at `/v2/26R2/`. Its retained
artifacts and receipts are in `tmp/filesystem-v61-release`.

Both packaged variants pass the 64-check DirectMusic probe on native Windows.
The web package also passes in ST, MT, ST JIT and MT JIT, with a full-package ST
control; revision 60 reproduces the three missing-interface failures. Both
candidates reach Ski Resort Extreme's menu and generate audio without loose
Wine overrides. Filesystem smoke, 136 builder tests, catalog/distribution tests,
Windows UI runtime checks and Java runner regressions pass. The qualification
record retains corrected test setup failures. Host playback quality, sustained
play and broad worker automation were not qualified.

Revision 60 is retained at `/v2/60/`. Artifacts and receipts are in
`tmp/filesystem-v60-release`. It corrects
the existing X11 input-thread patch so capture uses the foreground application's
cursor and visibility count. Both variants rebuild `winex11.so`; only that
module, `version.txt` and `changes.txt` differ from revision 59. All other member
bytes and ZIP metadata, including initialized prefixes and Wine update markers,
are preserved. The two numbered ZIPs match the original 26R2 downloads.
The 26R2 publication updated both ZIPs and the hosted catalog, leaving
`/v2/latest` on revision 59.

Both packages pass native cursor and input-queue probes, filesystem smoke tests,
and RollerCoaster Tycoon Demo's menu/Forest Frontiers checks without loose driver
overrides. Browser cursor checks pass in ST, MT, ST JIT and MT JIT, with a full-ZIP
ST control as well. The revision 59 controls reproduce the cursor failure.
Windows UI integration (61 checks), builder tests (136 checks), distribution
resource tests and Java runner regressions pass. Source and build records are
retained separately; broad worker automation and sustained play were not run.

Revision 59 is published at `/v2/59/` with the installer dialog
flash fixes. It rebuilds matching win32u, X11 and PostScript Unix modules for
both variants and preserves revision 58's initialized prefixes, `wine.inf`
timestamps, update markers, flood-fill fix and separate WebGL DLLs. It supplied
the native catalog, automation pin and web defaults before the revision
60 update. Use an engine
with the accompanying Background=None mapping fix. The hosted legacy catalog
and `/v2/latest` selected revision 59 at publication. Only the full and web ZIPs
and hosted catalog were uploaded; source and build records remain local. Validation and
publication receipts are in `tmp/filesystem-v59-release`.

Revision 58 published the flood-fill color comparison fix from candidate 57,
with source and build records kept outside the runtime archives. The native
catalogs, automation96 and `/v2/latest` selected `/v2/58/`; the published `/test/`
website still uses its web variant. Its patched binaries pass Bang! Bang!'s
seven screenshot gates in all four browser modes and native playback, plus the
12-case native color probe. Binary qualification is in `tmp/bang-sky-20261208`;
final archive validation and publication records are in `tmp/filesystem-v58-release`.

Revision 56 selects the D3D7 vertex-storage policy in regular Wine and WebGL
source series v63. Software vertex processing and pretransformed buffers use
CPU submission; untransformed hardware T&L buffers retain GPU storage and
indexed-draw caching, with a retained CPU shadow. Existing screen-extents
handling is preserved. There are no application-name or Windows-version gates.
It also includes revision 55's active-light reset fix. Relative to that qualified
LAN candidate, only regular Wine `ddraw.dll.so`, WebGL `ddraw.dll`, `version.txt`
and `changes.txt` change; all other member bytes and ZIP metadata are preserved.

Both final variants pass the 48-case, 288-draw, 3,641-check lifetime matrix in
all four browser modes and on native Win32/x64. Filesystem smoke and 136 builder
checks pass. Release artifacts and validation records are retained in
`tmp/filesystem-v56-release`. The original release remains available at `/v2/56/`.

Revision 54 remains available at `/v2/54/`. It serializes setupapi's device-instance table access
and gives the fixed-function GLSL material structure a name, preserving emissive
and shininess uniforms on the affected Intel OpenGL driver. Both regular Wine
variants rebuild `setupapi.dll.so` and `wined3d.dll.so`; all other revision 53
runtime files and ZIP metadata are preserved, including the v61 WebGL PE DLLs.

Focused validation includes fresh 3DMark2001 native and four-target browser runs,
both filesystem variants of 3DMark06 and Vantage on native Windows, material
probes, filesystem smoke tests, 62 native UI checks and 136 builder tests.
Source, build and validation records are retained in
`tmp/filesystem-v54-material95`. Prior intermittent installer and Vantage failures remain
recorded; later passing controls do not establish that those issues are fixed.

Revision 53 remains available at `/v2/53/`. Its WebGL shaders emit
only active clip distances, avoiding varying-slot exhaustion and black Canyon
water in 3DMark05 on ARM Linux. Only WebGL `wined3d.dll`, `version.txt` and
`changes.txt` differ from revision 52; regular Wine and all other files and ZIP
metadata are preserved. The source series is v61.

Both variants pass the 1,655-check, 54-draw clip probe in all four browser modes
on Windows, Linux x64, Mac and ARM Linux (32 runs). Packaged 3DMark05 passes all
four full-filesystem modes plus web JIT on Windows, Linux x64 and Mac, and
full/web JIT on ARM (17 runs). ARM also passed all four modes with the identical
new DLL before packaging. Filesystem smoke tests, 62 native UI checks, builder
tests and Java runner regressions pass. Broad Jenkins qualification follows the
new pins. Source, build and validation records are retained in
`tmp/filesystem-v53-release`.

Revision 52 remains available at `/v2/52/`. It restores cooperative
Win16 message scheduling for busy timer/paint queues, fixing Monkey Island's
original InstallShield cleanup helper starving another installer task. It also
includes the conditional WebGL clip-distance support from unpublished candidate
51 (source series v60). Only regular Wine `user.exe16.so`, WebGL `wined3d.dll`,
`version.txt` and `changes.txt` differ from published revision 50.

Both variants pass all four browser modes of the 27-case Win16 probe and their
filesystem smoke checks. The full filesystem also passes 62 native UI integration
checks. The final module passed 900 native checks on each Windows engine. Packaged revision 52
passed Monkey Island on all four browser targets on Windows, Linux x64, Mac
and Linux ARM64, plus native Win32/x64. SimTower and WinTrek passed those two
native engines and all four browser targets. Full Jenkins qualification follows
the new pins. Build, source and validation records, including candidate 51's
clip-distance qualification, are retained in `tmp/filesystem-v52-release`.
See the [Win16 scheduling probe](probes/win16-message-yield.md).

Revision 50 remains available at `/v2/50/`. WebGL framebuffer downloads use the
existing color conversion used for texture downloads, correcting red/blue reversal in
3DMark2001 SE image-quality output. Only `C:/webgl/wined3d.dll`, `version.txt`,
and `changes.txt` differ from 49. Regular Wine, all other runtime files, prefix
settings, and ZIP metadata are preserved. All eight WebGL DLLs were rebuilt
from source series v59. Both variants pass the 60-check framebuffer probe in
all four browser modes, filesystem smoke checks, and 62 native UI integration
checks. The original 3DMark installer and image-quality flow also pass all four
browser modes. Full Jenkins application qualification follows the new pin.
Threaded browser engines need `5d15301fd` or later for preserved framebuffer
pixels after presentation. Build, test and source records are retained in
`tmp/filesystem-v50-release`.

Revision 49 remains available at `/v2/49/`. Regular Wine DirectDraw uses its CPU vertex-buffer
path for D3D7, preserving retained Lock pointers and uploading current vertex
colors for each draw. This fixes Links 2003's native course-loading fault.
Only `ddraw.dll.so`, `version.txt`, and `changes.txt` differ from revision 48;
the eight WebGL DLLs, other runtime files, prefix settings and ZIP metadata
are preserved. Both variants pass the 71-check lifetime and 189-check extents
probes on Win32 and x64. DirectDraw's D3D, visual and reference-count groups
retain the same results as revision 48. Links installation/gameplay, all four
browser targets, filesystem smoke tests and native UI integration also pass.
Full Jenkins application qualification follows the new consumer pin; broad
D3D7 performance and sustained memory-use tests were not run. Build, source,
test and publication records are in `tmp/filesystem-v49-release`.

Revision 48 remains available at `/v2/48/`. It rebuilds all eight WebGL DLLs from source series v58
with packed RGB565 uploads and supported packed readbacks. Only
`C:/webgl/wined3d.dll`, `version.txt`, and `changes.txt` differ from revision 47;
regular Wine, prefix settings and all other archive contents are preserved.
MechCommander 2 requires an engine containing `39a6f6599` or later and
`BOXEDWINE_WEBGL_THREAD_CANVAS=0` for its shared-context presentation fix.
Updating the filesystem does not replace an already published browser engine.
Build, test and publication records are in `tmp/filesystem-v48-release`.
See the [RGB565 transfer probe](../testing/wine/tests/webgl_rgb565_probe.md).

Revision 47 remains available at `/v2/47/`. It fixes initial X11 focus when a
new GUI thread has not retrieved a message: Wine now uses `CurrentTime` instead of translating a zero
message timestamp into a stale X timestamp. This restores captured input when
Force Commander switches from its splash screen to the main menu. Use an engine
containing `51672e67e` or later for the matching X11 pointer-grab ownership fix.
Updating the filesystem does not replace an already published browser engine.

Both regular Wine variants were rebuilt. Only `winex11.so`, `version.txt`, and
`changes.txt` differ from revision 46; all other payloads and ZIP metadata,
including the eight WebGL DLLs from source series v57, are preserved. Build and
validation records and publication receipts are in `tmp/filesystem-v47-release`.
See the [initial-focus reproducer](probes/x11-initial-focus.md),
[queue regression probe](probes/clipcursor-reentrancy.md), and
[DirectInput capture coverage](probes/dinput-capture-thread.md).

Both v47 packages pass the unchanged Deadlock, Fire Fight, and Real Deal
installation/gameplay recordings and the queue and picking probes. Browser
capture and queue checks and AbiWord pass in all four modes; native UI settings,
shutdown, package validation, and builder checks also pass. The native Xvfb focus
reproducer passes three runs. Full graphics/Cinebench and cross-platform worker
suites were not run, nor was a new Force Commander gameplay session with the
final ZIPs. The web driver is byte-identical to the diagnostic driver that
reached the mission briefing after selecting Single Player.

Revision 46 remains available at `/v2/46/` with the captured-input helper's
installer regression fix. Its build records, validation outputs, and publication
receipts are in
`tmp/filesystem-v46-release`. The helper uses a
posted request and completion event, preserving the caller's message-queue
wake masks and avoiding application message reentrancy. Only
`winex11.drv.so`, `version.txt`, and `changes.txt` differ from revision 45.
All other runtime contents and ZIP metadata are preserved, including the
separate WebGL DLLs from source series v57.

Use an engine containing `38e3b207e` or later: the captured-input helper also
requires Boxedwine's `XGetWindowAttributes` implementation. Replacing a
filesystem does not update an already published browser engine. See the
[queue regression probe](probes/clipcursor-reentrancy.md) and
[DirectInput capture coverage](probes/dinput-capture-thread.md), including its
remaining intermittent motion-test limitation.

Both packaged variants pass the unchanged Deadlock, Fire Fight, and Real Deal
installation/gameplay recordings, the queue-wakeup probe, and all 189 Direct3D
extents checks. The rebuilt browser engines pass queue and captured-input checks
in ST, MT, ST JIT, and MT JIT, plus the unchanged AbiWord recording in all four
modes. Native UI lifecycle and package checks pass. The expanded UI settings
test timed out once during concurrent builds; the v45 control and subsequent
v46 run passed. All attempts are retained with the release artifacts. A new
Force Commander gameplay session and the cross-platform Cinebench suite were
not run for this release.

Revision 45 is published at `/v2/45/`; the tested archives and publication
receipts are in `tmp/filesystem-v45-release`. It rebuilds regular Wine's X11
driver separately for the full and web variants to fix Force Commander's
captured-mouse polling hang. The pointer grab and event pump run independently
of the application's window thread, allowing DirectInput to receive releases
while that thread waits on an application lock. Only `winex11.so`,
`winex11.drv.so`, `version.txt`, and `changes.txt` differ from revision 44.
All WebGL DLLs, other runtime files, prefix settings, permissions, and empty
directories are preserved. The web ZIP remains below 100,000,000 bytes.

The [DirectInput capture probe](probes/dinput-capture-thread.md) passes with the
packaged driver in Chrome ST, MT, ST JIT, and MT JIT modes for DirectInput 7/8,
including blocked-window-thread releases. The same ST control fails on v44.
The full archive also passes both interfaces in ST. Native graphics probes,
UI startup/stop checks, and the unchanged AbiWord recording in all four browser
modes pass. These are targeted regressions; a new Force Commander gameplay
session with the final archives was not run. Its publication advanced the
public `/v2/latest` symlink and legacy catalog to revision 45.

Revision 44 remains published at `/v2/44/`; its tested artifacts and publication
receipts are in `tmp/filesystem-v44-release`. It rebuilds
regular Wine's DirectDraw module separately for the full and web variants and
all eight WebGL DLLs from source series v57. Only the regular `ddraw.dll.so`,
`C:/webgl/ddraw.dll`, `version.txt`, and `changes.txt` differ from revision 43.
The update fixes Force Commander unit picking and move orders above selected
troops. Its versioned archives remain available for existing pinned installations.
Fresh HTTPS downloads through both versioned and latest URLs passed size,
SHA-256 and profile validation; the hosted catalog also matches the staged copy.

Revision 43's full and web filesystem ZIPs remain available at `/v2/43/`.
The tested artifacts and publication receipts are in `tmp/filesystem-v43-release`.
They are incremental updates of the exact published revision 42 archives:
only `C:/webgl/ddraw.dll`, `version.txt`, and `changes.txt` differ. All eight
WebGL DLLs were rebuilt from the v56 series; the other seven are byte-identical.
The update fixes Links 2003 Quick Start by using DirectDraw's existing CPU
vertex-buffer path in WebGL. Retained Lock pointers stay valid, each draw
uploads current data, and normal reference-counted cleanup frees the buffer.
Regular Wine, addons, registry hives, permissions and empty directories are
preserved. Published demo build pages retain their original pins;
new site publications use revision 49.
The unchanged base remains at `/v2/37/TinyCore15WineBase.zip`. Do not upload
to boxedwine.org automatically; publication requires an explicit user request.
The base, full and web ZIPs include GStreamer AVI parsing. Build/source/license records, including
records inherited from older packages, are kept in separate release bundles,
not in the runtime filesystems. Historical published ZIPs remain unchanged.

Build the incremental base with `build_avi_base.py --work-dir <fresh WSL directory>
--base <v33 base ZIP>`. It verifies the parent and plugin hashes and retains every
non-documentation parent member and its permissions. `runtime_documents.py`
defines the shared packaging exclusions. `*-records.zip` contains excluded
records; `TinyCore15WineBase-avi-sources.zip` contains the parser source and recipe.
`probes/avi-playback.c` checks demuxing, duration, a decoded frame, stopping
while paused and playing the same graph to completion after restart.

Wine 11 includes
[`wine11_desktop_close_timer.patch`](patches/wine11_desktop_close_timer.patch)
in new builds. It preserves the pending desktop-close timer when explorer starts
its own worker threads after the last application exits. A new application still
cancels the timer. This fixes cancellation during desktop initialization; it
does not increase a shutdown timeout or forcibly terminate Wine services.
Revision 38 includes this patch in both full and web ZIPs; v37 is unchanged.

New Wine 11 builds also apply
[`wine11_integer_exceptions.patch`](patches/wine11_integer_exceptions.patch).
It distinguishes division overflow from a zero divisor, corrects the
exception address for `INT 4`/`INTO`, and clears TF in the context delivered to
user exception handlers. Revision 39 includes this patch in both full and web
filesystems. Use a Boxedwine runtime with the corresponding CPU exception fixes;
the browser engine must also be rebuilt when adopting this revision.
The [CPU exception probes](../testing/cpu/README.md) describe native Windows,
Linux and Boxedwine comparisons and the Wine decoder regression test.

[`probes/test_desktop_close_timer.py`](probes/test_desktop_close_timer.py)
executes the actual Wine server timer code with a deterministic timer queue.
Run it under WSL/Linux with `--wine-source <configured Wine tree>` (and
`--wine-build <build tree>` for an out-of-tree build). It checks manager threads,
new application arrival, system threads, and the final `WM_CLOSE`. The native UI's
`--runtime-only --window-check` tests also require first-frame cancellation to
return exit code 0 using the candidate filesystem.

An additional startup race can remove the last application before explorer
registers the desktop window's owner. No close timer is armed in that ordering.
New Wine 11.0 builds also apply
[`wine11_desktop_close_before_owner.patch`](patches/wine11_desktop_close_before_owner.patch)
after the timer patch. It remembers the departure and rechecks when the owner
registers; new applications can still keep the desktop open, and explicitly
started idle desktops remain open. The timer regression covers both orderings,
new application arrivals, manager workers, and system threads. Keep the strict
first-frame integration check. Filesystem revision 41 includes both desktop
shutdown fixes in the full and web variants.

New Wine 11.0 builds apply
[`wine11_ddraw_extents.patch`](patches/wine11_ddraw_extents.patch) to regular Wine
in both variants. Force Commander uses legacy Direct3D screen extents for unit
picking. Wine's stub returned the whole viewport, so empty terrain above troops
could select a unit and reject move orders. The patch measures submitted vertices,
including camera transforms, viewport clipping, resets and accumulation. It uses
the existing CPU vertex-buffer path only when an untransformed draw requests
extents. Vertex blending retains conservative bounds; clipping-status bits and
ProcessVertices / execute-buffer extents remain unimplemented.

The [D3D7 extents probe](probes/d3d7-extents.c) passed 189 checks on native Windows
and on Boxedwine with the rebuilt DLL; the original filesystem failed 28 checks.
It covers immediate, indexed, strided, system-memory and device vertex-buffer
draws, including native's special treatment of XYZRHW buffers. Compile using the
command in the source header and optionally pass a Windows output filename to
avoid console escape sequences. Require `D3D7_EXTENTS_PASS` in that output:
the native runtime's successful shutdown alone does not establish probe success.
Force Commander demo upward movement was also confirmed in an isolated native
runtime with the original game executable. This is a stock Wine issue, still
present in upstream master `97027f879ba9a36dbe594720d4710818536e5433` (Wine 11.22)
when checked on 2026-11-22. Filesystem revision 44 includes rebuilt regular
Wine modules for both variants and the same fix in the separate `C:/webgl` PE DLL
through source series v57.
The packaged v44 full and web archives pass all 189 extents checks in fresh
native roots. The WebGL copy passes the same checks in Chrome's ST, MT, ST JIT,
and MT JIT modes; the full archive also passes in ST JIT. No loose DLL override
is used for these package checks.
Native UI startup cancellation and clean shutdown also pass. Its complete
settings round-trip passed once but hit configuration time limits in repeat
runs; that qualification limitation is retained in the local validation logs.

New Wine 11.0 builds also apply
[`wine11_x11_initial_focus_time.patch`](patches/wine11_x11_initial_focus_time.patch).
A fresh GUI thread has no message timestamp to translate. Use the existing
`CurrentTime` fallback so an unmanaged game window can receive X11 focus after
a splash screen. Without focus, Force Commander's independent input-thread
capture cannot start and its button-release wait can still hang. The
[initial-focus regression](probes/x11-initial-focus.md) checks actual X focus
under native Wine/Xvfb without forcing it from the runner. This patch is selected
for future full and web builds; it is not included in published filesystem v46.

In revision 72, [the MapNotify patch](patches/wine11_x11_map_focus.patch)
replaces filesystem 71's mouse capture exception. Halo Trial activates its
main window before X11 can focus it. When the window becomes viewable, Wine
retries if that window still has Win32 focus and is in the foreground.
The existing child control path and cursor capture checks stay in place.
Run the [focus probe](probes/x11-initial-focus.md) both with and without
`--before-map` when testing changes to activation.

Wine 11 includes
[`wine11_wined3d_msaa_upload.patch`](patches/wine11_wined3d_msaa_upload.patch).
It supports CPU image uploads to multisampled OpenGL textures through a temporary
single-sample texture and a framebuffer blit. This fixes Z: Steel Soldiers demo's
splash screens while retaining its requested antialiasing. The patch is shared
WineD3D code and does not require an application setting. The Windows comparison,
regression probe and validation results are in
[`probes/d3d8-msaa-upload.md`](probes/d3d8-msaa-upload.md).
Filesystem 36 includes this fix; published v35 archives remain unchanged.
The same release includes the shared DirectPlay startup fixes described in
[`probes/dpnet-startup.md`](probes/dpnet-startup.md).

New Wine 11.0 builds also apply
[`wine11_dpnet_lan.patch`](patches/wine11_dpnet_lan.patch) after the startup
fixes. This enables DirectPlay 8 peer sessions between patched Boxedwine
instances on a trusted IPv4 LAN. See the
[LAN probe](probes/dpnet-lan.md) for compatibility limits and test steps.

New Wine 11.0 builds apply
[`wine11_dsound_sse_resampler.patch`](patches/wine11_dsound_sse_resampler.patch)
to both the main and web variants. This backports 32 upstream DirectSound
resampler commits through `61e1bac10fc85a527e0fa200f409de55f723f238`, including
the FIR filter and arithmetic prerequisites for SSE upsampling/downsampling.
The patch header records every selected upstream commit. Wine 11.21 already
contains the SSE resampler and does not select this backport.

The tested backport improved Halo Trial's opening-beach sample from 5.21 to
6.67/6.72 frames per second, with normal audio reported in both enabled runs.
These were manual scene starts, not a deterministic timedemo. The patch changes
the FIR filter as well as its implementation, so output is not bit-identical to
Wine 11.0. Filesystem revision 25 rebuilds both Wine variants with this patch. When
changing a Wine patch, rebuild Wine before assembling a filesystem;
`--phase assemble` alone can reuse old Wine binaries.

### DirectSound host mixing and DirectMusic volume

New Wine 11.0 builds use
[`wine11_dsound_host_mixer.patch`](patches/wine11_dsound_host_mixer.patch)
after the SSE backport. Wine probes the Boxedwine engine once when loading
DirectSound. Older engines use Wine's mixer. Existing Wine packages keep
working with a new engine and need a rebuild to use acceleration.

Wine retains buffer locks, playback state, positions and notifications. For
each eligible voice, it passes a block to the
[Boxedwine mixer](../../source/kernel/dsound_mixer.h) using a synchronous
private i386 `prctl` option (`BWA1`). The mixer reads PCM and Wine's FIR
coefficients from guest memory and writes a stereo float block. No pointers
survive the call. Native builds and WebAssembly use the same implementation.
The final device stream still goes through the existing SDL or AudioWorklet
backend.

The fast path supports mono and stereo unsigned 8-bit PCM, signed 16-bit
PCM and 32-bit float input with stereo output. Voices with effect filters,
other formats, or blocks above 4096 output or 8192 input frames stay in
Wine. A rejected request leaves the destination untouched.

Pass `-env BOXEDWINE_DSOUND=mode` to Boxedwine before `/bin/wine`.

| Mode | Behavior |
| --- | --- |
| `mix` (default) | Convert, resample, apply Wine's channel gains and accumulate on the host. |
| `resample` | Convert and resample rate-changing voices on the host. Wine applies gains and mixes. |
| `wine` | Run Wine's original software mixer. |
| `verify` | Compute both results for eligible voices, play Wine's output and log `Host mismatch` for absolute differences of at least 0.000001. |
| `silent` | Skip voice processing while advancing cursors and notifications for timing comparisons. |

Use `-env BOXEDWINE_DSOUND_PROFILE=1` to report QPC ticks and output
frames summed over 128 voice calls. The `host` count reports how many calls
used acceleration or compared results. The mode numbers are 0 for Wine,
1 for resampling, 2 for full mixing, 3 for verification and 4 for silent.
These timings cover voice processing only. `-nosound` still runs the mixer.

Build [the DirectSound probe](probes/dsound-host.c) with the command at the
top of the file and put its executable in the guest root. Run the following
with the matching locally assembled filesystem.

```sh
Boxedwine -root "$ROOT" -zip "$WINE_ZIP" -nosound \
  -env BOXEDWINE_DSOUND=verify -env BOXEDWINE_DSOUND_PROFILE=1 \
  /bin/wine /dsound-host.exe
```

Check for `DirectSound host probe passed`, nonzero host counts and no
`Host mismatch` errors. Repeat with an older engine and expect zero host
counts. The test covers looping, one-shot playback, volume, pan, changing
frequency and both resampling directions.

[`wine11_dmusic_path_volume.patch`](patches/wine11_dmusic_path_volume.patch)
applies to the main and web builds after the ADPCM patch. DirectMusic
retains the selected or default audio path through wave dispatch. Separate
DirectSound duplicates share decoded samples while retaining independent
volume and cursors per path. Volume changes apply immediately to playing
and future waves. Timed fades and MIDI synthesis gain are outside this path.
To check Rise of Nations, enable `WINEDEBUG=fixme-all,+dmime`, open the
sound options and move the music slider while music is playing. In the
`update_wave_volume` traces the same music buffer should change volume
without changing the effects path. Repeat in `wine` mode to check the
volume fix independently of the fast path.

New Wine 11.0 builds also apply
[`wine11_dsound_primary_owner.patch`](patches/wine11_dsound_primary_owner.patch)
to both variants. Each DirectSound object owns its primary buffer interface and
control flags, while the audio device remains shared. This lets Force Commander's
SMUSH movie player request volume control independently of the game's Miles
audio object. See the [DirectSound regression probe](../testing/wine/README.md#directsound-primary-buffer-regression)
for the Windows comparison and local test commands. Revision 40 includes this fix
in both the full and web filesystems.

New Wine 11.0 builds also select
[`wine11_dmime_dsound8.patch`](patches/wine11_dmime_dsound8.patch), which makes
DirectMusic's automatically created sound object support `IDirectSound8`.
Ski Resort Extreme requires that interface and otherwise disables all audio.
See the [DirectMusic initialization probe](../testing/wine/README.md#directmusic-audio-initialization)
for the native Windows comparison and remaining music limitation. Both revision
61 candidates include the rebuilt module; published revision 60 does not.

`build_filesystem.py` builds Wine, initializes a new prefix in Boxedwine, installs
Wine Gecko, and adds the graphics components. It does not read an existing full
Wine filesystem to construct the result. Its inputs are the pinned TinyCore
runtime base, upstream sources/releases, and the patches in this repository.
The TinyCore base supplies the Linux runtime and Boxedwine's Linux graphics
libraries, including the XF86VidMode gamma bridge; this command rebuilds Wine
and the addon DLLs, not the TinyCore OS. Build the updated base separately with
`build_x11_base.py` against the pinned v28 media base.

Use Ubuntu/Debian WSL with the dependencies below and a working WSLg display.
Keep the build directory on WSL's Linux filesystem, even if this checkout is
under `/mnt/c`. The complete build additionally uses Python 3.12 or later
(safe tar extraction), `i686-w64-mingw32-gcc`, and GNU common license texts.
It downloads a pinned Linux LLVM-MinGW toolchain for CNC DDraw and psVoodoo.
Building the gamma base also needs the 32-bit X11 development library
(`libx11-dev:i386`) and VidMode headers (`libxxf86vm-dev`).

```bash
python3 /mnt/c/Boxedwine2/tools/buildWine/build_filesystem.py \
  --work-dir "$HOME/boxedwine-wine11-build" --jobs 12
```

The profile is [`filesystem_wine11.json`](filesystem_wine11.json). It pins
Wine 11.0, Gecko 2.47.4 x86, DXVK 3.1.1 x32, CNC DDraw 6.9 with the OpenGL
loader fix, psVoodoo `67fcb0a` with the saturated W-depth cockpit fix, the
v59 WebGL series, and LLVM-MinGW. psVoodoo is built from a private source snapshot
with the profile's local patches applied. Its build cache checks the base revision,
patch hashes, and toolchain pin. The filesystem includes the patched source archive,
patches, and build manifest; the manifest's revision identifies the local snapshot.
The filesystem revision is 48. Its `changes.txt` comes from
[`changes_wine11.txt`](changes_wine11.txt), including the earlier release history.
Web builds prepend [`changes_wine11_web.txt`](changes_wine11_web.txt), which describes
the web variant and lists the measured compressed-size savings from its removals.
The builder checks that its first entry matches the configured revision.
Downloads are checked against their sizes and SHA-256 values. WebGL outputs
are checked against the existing DLL manifest. Wine includes the localhost
file-URI fix and the existing startup, DirectInput, setupapi, and FAudio patches.
It also keeps the system-memory allocation for WineD3D surfaces with persistent
GDI device contexts. Without that fix, consecutive DirectDraw flips can free a
buffer still referenced by a bitmap, then crash on a subsequent blit (Daytona USA).
[`probes/ddraw-flip.c`](probes/ddraw-flip.c) reproduces this independently of the
game: compile with an i686 Windows C compiler and `-lddraw -ldxguid -luser32`,
then run under Wine with `WINE_D3D_CONFIG=renderer=gdi`. It must print
`DDRAW_FLIP_PASS`; the unpatched Wine 11 build faults during the first iteration.
The separate PE32 WineD3D in `C:/webgl` includes the same lifetime fix, pinned by
[`webgl_filesystems.json`](webgl_filesystems.json) and the
[v63 patch manifest](../testing/wine/webgl-test-divergences-v63.json). To test that
copy, place the probe in `C:/webgl` and set `WINEDLLOVERRIDES=ddraw,wined3d=n`.
Keep `webgl_filesystems.json` as the single current manifest and update it in
place for each release. Older release and experimental manifests are available
in Git history; paths recorded in old validation reports refer to those historical files.
The current configuration pins the DLLs, source patches, and final
archives in its `full-v59` and `web-v59` profiles. The complete filesystem is
assembled by `filesystem_wine11.json`. The [release checklist](RELEASING.md)
covers validation and publication.
The v37 prefix leaves the renderer registry values unset. The profile records
these as `null`, which requires their absence during validation.

Revision 27 seeds `HKCU\Software\Wine\Direct3D\VideoMemorySize`
as the string `512` in newly generated prefixes. Both regular and web variants
use `video_memory_size_mb` from `filesystem_wine11.json`; the standalone Wine
builder uses the same 512 MiB default. This bounds WineD3D's texture-memory
budget for the 32-bit guest instead of using a modern GPU's multi-gigabyte
capacity. It is a compatibility default, not a limit inherent to 32-bit D3D.
Explicit global values and `AppDefaults\<exe>\Direct3D` overrides are preserved.
DXVK has its own memory settings and does not use this WineD3D registry value.
Existing application prefixes and the v26 ZIPs are unchanged.

Revision 27 rebuilds both Wine variants and the separate WebGL DLLs with the
Sims 2 extended vertex-constant support and pre-Vista A8 render-target fallback.
Extended constants use sparse uploads and buffers are released with their owning
OpenGL context current. WebGL's constant deduplication cache covers the larger bank.
Revision 28 rebuilds Wine targeting GLib 2.78 and adds a new TinyCore base with
PCRE2 10.42, ASF demuxing and WMV/WMA decoders. It includes the minimal ASF writer
availability filter and fixes ASF reader seek/preroll deadlocks. Encoding remains
unsupported. The v51 WebGL DLLs retain their revision 27 identities.
Build the base and accompanying source bundle with `build_media_base.py`; its
pinned inputs, exact FFmpeg configuration, licenses and runtime inventory are
included in the result. The web archive uses lossless `advzip` recompression to
remain below 100,000,000 bytes, with every member verified before and after.
For the v31 base, run `build_x11_base.py --work-dir <fresh WSL directory>
--base <v28 TinyCore15WineBase.zip> --boxedwine <native Linux Boxedwine>`.
It verifies the v28 input, builds the gamma bridge, updates the guest loader
cache, and packages its sources and license. Pin the resulting base's URL,
size and SHA-256 in `wine_builds.json` and audit `web_runtime_policy.json`
against the base delta before assembling the full and web archives.
Revision 29 backports upstream ASF reader fixes for unconnected pins, stopped
seeks, and destruction order. The remaining local delivery patch only creates
workers for blocking outputs and preserves safe flushing and seek timestamps.
Revision 30 removes periodic WMV playback pauses by requesting ASF samples ahead
of time and letting the DirectShow renderers schedule presentation. The existing
bounded delivery queues and allocators still limit buffering. Both variants
include the reader fix and its blocking/nonblocking read-ahead regressions.
Revision 31 fixes builtin DLL aliases across WinSxS paths, allowing the Sims 3
launcher to use Wine's builtin VC80 runtime. Both variants now include
`/usr/local/lib/libXxf86vm.so.1`, built from `tools/fs_passthrough/x11/Xxf86vm.c`.
The v31 base includes this library and a refreshed guest `ld.so.cache`. Fullscreen
gamma correction requires the matching Windows OpenGL engine; older engines
and unsupported backends safely report the extension as unavailable. The
v51 WebGL PE DLLs are unchanged.
Revision 33 adds GStreamer's WAV parser (`libgstwavparse.so`) to the base,
full and web archives. This fixes RalliSport Challenge's main-menu stall when
DirectShow tries to play its PCM WAV menu music. Existing v31 Wine and WebGL
binaries are unchanged. Build the incremental base with
`build_wav_base.py --work-dir <fresh WSL directory> --base <v31 base ZIP>`;
it verifies the base and TinyCore package hashes and packages the plugin's
license, provenance and upstream source bundle. Pin its resulting size/hash in
`wine_builds.json` and `web_runtime_policy.json` before assembling both variants.
[`probes/wav-playback.c`](probes/wav-playback.c) checks DirectShow loading,
duration and playback completion using a generated PCM WAV.
Revision 35 adds 16-bit RGB565 modes to the separate WebGL WineD3D's existing
32-bit list. The engine continues supplying 640x480, 800x600, 1024x768 and the
starting resolution without duplicates. Both variants contain the v53 WineD3D;
the seven other WebGL DLLs, v33 base and regular Wine binaries are unchanged.
The archives use new immutable `/v2/35/` URLs. The
[filesystem changelog](changes_wine11.txt) records the release changes.
The legacy catalog remains at `/v2/26R2/filesV2.xml`; `/v2/latest` is a directory
symlink to the current published revision. The unchanged base remains pinned to `/v2/33/`.
Browser deployments need this branch's XRandR mode-list update as well as the
engine update advertising WebGL 2
uniform buffers to Wine; rebuilding the filesystem alone cannot update a
deployed engine. Revision 28 media playback also needs the CPU FPU-reset and
pthread floating-point inheritance fixes from this branch. See the
[web build guide](../../project/emscripten/buildInstructions.md).

Revision 26 adds constant-upload deduplication, fewer vertex-array disables,
and a smaller streaming vertex buffer to reduce per-draw WebGL overhead.
It retains revision 25's DirectSound backport. All eight WebGL DLLs were rebuilt
from the v50 source series; only WineD3D differs from the v25 DLLs. The verified
regular Wine binaries were retained, with fresh packaging and prefix setup.
The ZIP writer gives Wine directories explicit executable permissions.
UI, Jenkins, native automation, and demo-site repository pins select the
published v45 archives. The hosted legacy catalog and `/v2/latest` directory
symlink also select v45.
Demo pages are published separately after verifying their filesystem inputs.
Revision 26 retains the earlier WebGL fixes from revisions 24 and 25. Direct GLSL
generation for fixed-function shaders reduces compilation stalls, and signed Q8W8V8U8
normal-map textures enable 3DMark2001 SE Nature. Both variants package the
same newly rebuilt `C:/webgl/wined3d.dll` with the v50 performance patches.

Revision 23 added native-compatible Win16 `CopyRect` fault recovery for invalid
source and destination rectangle pointers. This lets the original Robot City
executable quit cleanly without a game patch or loose Wine DLL override.
The [CopyRect comparison](probes/copyrect16.md) documents the Windows 3.1
reference behavior and probe. Both Wine variants include the patch; the
separate WebGL DLL hashes remain unchanged.

Revision 22 added Win16 CD-ROM read-only opens and fixed palette rendering and
software cursor save-under in 8-bit games such as Robot City. These fixes also
require the current engine's indexed drawing and root-window readback changes.
[`probes/paletted-window.c`](probes/paletted-window.c) and
[`probes/paletted-cursor-save-under.c`](probes/paletted-cursor-save-under.c)
exercise custom window palettes, reserved colors, DDB/DIB copies and restoring
the static system palette. Compile each with `i686-w64-mingw32-gcc` and
`-lgdi32`, and run against each packaged ZIP with `-resolution 640x480`,
first `-bpp 8` and then `-bpp 32`; both must report zero failures.
The separate WebGL DLL identities remain unchanged.

Revision 21 refreshed CD-ROM volume information and added media-change
notifications after eject/reinsert. The separate WebGL DLLs are unchanged from
revision 20. [`probes/cdrom-media-change.c`](probes/cdrom-media-change.c) checks
volume queries and removal/arrival notifications with an ISO labelled
`BOXEDWINE_CD`, mounted with `-cdrom <image.iso> d`. Compile it with
`i686-w64-mingw32-gcc -O2 -o cdrom-media-change.exe tools/buildWine/probes/cdrom-media-change.c -luser32`.
Run it from a fresh root against each packaged filesystem; it must print
`CDROM_MEDIA_PASS`. The probe accepts an optional drive letter, for example
`cdrom-media-change.exe e` with the browser's default CD-ROM drive E: (D: is
reserved for browser file storage).

Revision 20 fixes partial stream output in both regular WineD3D and the separate
WebGL PE DLL. The existing WebGL capability limits remain unchanged.
See the D3D10 regression probe below. Revision 20 remains available for rollback.

Revision 18 adds the Vantage stream-output overflow query, CPU-lockable format support,
DXGI fullscreen activation, GetDIBits header/palette, and LFH publication fixes.
The separate WebGL PE DLLs carry the applicable DXGI and WineD3D changes too.
The ordered patches are recorded in [wine_builds.json](wine_builds.json).

Revision 17 includes six compiler patches for 3DMark06: static HLSL helpers,
constant disassembly/reassembly (including scientific notation), separated
folding passes, safe loop unrolling, legacy constant `pow`, and `texCUBElod`.
The source series for regular Wine and the separate WebGL D3DX DLLs includes
these fixes. The PE D3DX DLLs import Wine's shared builtin compiler modules.
Revision 17 is published; subsequent filesystem changes require a new revision
and URL. These patches change shader compilation, not
the selected graphics renderer. [wine_builds.json](wine_builds.json) records
their application order; the [patch files](patches/) retain the source changes.

Revision 19 includes `wine11_shader_disassembly_color.patch`.
3DMark06's Perlin Noise feature test disassembles and reassembles a vertex
shader; Wine 11 changes `dcl_color1` to the invalid `dcl_specular0` syntax.
The [patch](patches/wine11_shader_disassembly_color.patch) retains the color
semantic and its index. The original 64-case disassembly/reassembly probe
required identical bytecode and the result
`SHADER_COLOR_ROUNDTRIP_PASS cases=64 failures=0`; that standalone probe is not
included in this checkout. Both v19 variants include the patched shared compiler. The separate
WebGL D3DX DLLs use that compiler, so the v46 PE DLL hashes remain unchanged.
When repeating qualification, check the three builtin and two WebGL D3DX paths,
using `WINEDLLOVERRIDES=d3dx9_36,d3dx9_43=n,b` for the PE overrides.
Existing applications must select the new package to receive this fix.

Revision 16 includes `wine11_surrogate_lifetime.patch`, which lets an idle
COM surrogate exit after its hosted DLL releases its objects, factories and
server locks. This fixes 3DMark03 shutdown with Futuremark SystemInfo enabled.
See the [surrogate lifetime patch](patches/wine11_surrogate_lifetime.patch).
Repeat the application's startup and close checks when changing this behavior.

Wine 11 builds also include `wine11_clipcursor_destroyed_popup.patch`. SimTower
releases the cursor restriction and immediately destroys its floor-selection
popup. Wine otherwise drops the queued release because its target window no
longer exists, leaving subsequent mouse coordinates constrained to that popup.
The patch redirects that release to the surviving active window in the same
input queue. [`probes/clipcursor-popup.c`](probes/clipcursor-popup.c) exercises
three popup creation, clipping, destruction, and release cycles. Compile it with
`i686-w64-mingw32-gcc clipcursor-popup.c -o clipcursor-popup.exe -luser32` and run
in Boxedwine on an interactive desktop. It must print `CLIPCURSOR_POPUP_PASS`;
the unpatched build leaves all three released positions inside the old clip
rectangle. A sandbox desktop that cannot warp the host pointer cannot validate
the requested coordinates.
The same probe was also checked in native Wine 11 against WSLg's X11 server,
without Boxedwine: the original server failed all three releases at `(131,195)`;
the patched server passed all three at the requested `(500,400)`. This confirms
that the lost-release failure is reproducible independently of Boxedwine's X11
implementation.

After building Wine, the assembler removes the base's old prefix overlay before
running `wineboot`. It waits for the Wine server, then runs `wineboot -r` to finish
queued DLL replacements without forcing another update. Pending replacements
or leftover `dll*.tmp` files cause assembly to fail. The main variant installs
Gecko through `msiexec /qn`, then explicitly
registers `mshtml.dll`: disabling MSHTML during initial Wine setup suppresses
its COM registration as well as its interactive download. Guest exit markers
must report success; the mere existence of registry files is insufficient.
After installation, the builder removes the cached Gecko MSI from
`C:/windows/Installer`, matching its SHA-256 rather than its generated filename.
The installed Gecko files and registration remain; installer repair/uninstall
may require the original MSI. The downloaded MSI stays in the build cache.
It then adds `C:/dxvk`, `C:/ddraw`, `C:/webgl`, the Glide wrapper, and notices.
Packaging preserves empty directories created by Wine, including the user and
Windows temporary folders. Installers can fail to create their CAB files when
those folders are omitted. Archive comparisons include missing/added directories
as well as files, and the smoke test checks that the packaged user Temp folder
exists and accepts a temporary file.

Boxedwine currently needs SDL video initialized when Wine probes Vulkan during
setup, so this step uses WSLg rather than `-novideo`. No EULA or browser download
dialog needs user input. An existing Linux runner can be supplied with
`--boxedwine /path/to/boxedwine`; otherwise the current repository's Linux
release runner is built. `--wine-repository /path/to/local/wine-git` uses a
local source cache, while retaining the pinned source revision.

The result is `WORK_DIR/TinyCore15Wine11.0.zip`. The work directory also contains
`filesystem-build-result.json`, `filesystem-inventory.json`, addon hashes,
compiler/setup logs, and `filesystem-smoke.json`. A fresh-root smoke test checks
all eight local/network URI cases and loads `file://localhost/C:/gecko-probe.html`
in Internet Explorer. JavaScript reports parsed HTML, changed DOM text, and a
nonzero layout width to a temporary loopback-only HTTP listener. The builder
closes its own test browser after receiving the result. No public website is
needed for this test.

For file-by-file comparison only, add:

```bash
  --compare-to /mnt/c/path/to/old/TinyCore15Wine11.0.zip
```

The old ZIP is opened only after assembly to write `filesystem-comparison.json`.
The report separates missing, added, changed, and identical files. Recompiled
binaries and fresh registry data can differ even when the file set matches.
Modules for disabled hardware backends are intentional omissions from older
filesystems; see the backend policy below.
The old ZIP is never modified. The new archive is not uploaded or installed
into any existing container automatically.

Build phases can be retried independently with `--phase wine`, `addons`,
`assemble`, or `smoke`. `assemble` also runs the smoke test. These operate on
a dedicated build directory; source/build outputs are disposable. Previous
prefixes and assembly overlays are renamed within that directory on retries,
so a partial prefix cannot leak into a new candidate. `build_wine.py` remains
available for a Wine-only build without the complete addon assembly.

Run the packaging tests with:

```bash
python3 -m unittest discover -s tools/buildWine -p 'test_build*.py'
```

## Main and web runtime variants

All newly packaged Wine runtimes omit `/opt/wine/include` and static/import
libraries (`/opt/wine/lib/**/*.a`). Those files are SDK inputs, not application
runtime dependencies. The build source and compiler outputs remain available
in the work directory. Normal DLLs, Unix shared libraries and the independent
copies in the initialized Wine prefix remain unchanged by this pruning.

The main variant is still the default. Build the smaller web variant in a
**separate WSL work directory**:

```bash
python3 /mnt/c/Boxedwine2/tools/buildWine/build_filesystem.py \
  --variant web --work-dir "$HOME/boxedwine-wine11-web" --jobs 12
```

This produces `TinyCore15Wine11.0-web.zip`, with filesystem revision 26.
Use `--variant web` again when retrying individual phases. The assembler checks
the Wine configuration stamp and the addon manifest to prevent mixing variants.

The web variant:

- Builds Wine with `--without-vulkan --disable-winevulkan` and removes the guest
  Vulkan library. It neither downloads nor installs Gecko or DXVK.
- Removes Samba, binutils/flex, Git, SSH, p7zip, GNU coreutils, camera/USB packages,
  Kerberos, printing/discovery services, OpenSSL/curl/wget tools and their unused
  libraries. BusyBox supplies the basic shell utilities. Winetricks and Wine SDK
  tools are omitted. Embedded MSHTML pages requiring Gecko are unavailable.
- Keeps GnuTLS and certificates, fonts, media libraries, DirectX 10+ modules,
  D3DCompiler/D3DX9, CNC DDraw, Glide and the pinned WebGL DLLs. Retention does not
  imply that every backend works in a browser; the target application's browser
  tests are still required. The bundled DirectDraw test executable is omitted.
- Uses DEFLATE level 9 and requires the final archive to be **below 100,000,000
  bytes**, stricter than GitHub's 100 MiB single-file limit. An oversized candidate
  is rejected before replacing the final output. Empty prefix directories are
  preserved. No writable DLL or data file is deduplicated using symlinks.

[`web_runtime_policy.json`](web_runtime_policy.json) records the audited removals
against the pinned TinyCore base. No current package index or old full filesystem
is consulted during the build. Changing the base requires updating this policy.
The output includes filtered `installed.txt` metadata and `web-runtime.json`;
the work directory records the size/hash/structure check in
`web-runtime-validation.json`. The Gecko-free smoke test checks URI conversion
and the writable packaged Temp directory; the main smoke test also checks Gecko.

These commands build local candidates. They do not change published ZIPs,
download catalog checksums, existing containers, or the Jenkins demo root pin.

## Wine 11 DirectX-to-WebGL Filesystems

### WineD3D performance (v43, filesystem version 15)

Both regular Wine variants include the fog uniform cache, projection constant
cache and direct immediate map/unmap dispatch patches. The cache compares exact
float bits and is invalidated when programs or device state are recreated.
Only the single-threaded immediate dispatcher takes the direct map path.
The WebGL override contains the same optimizations and additionally expands
RGB565 uploads eight pixels at a time with SSE2. Desktop OpenGL already accepts
the packed RGB565 format; that WebGL-only expansion has no regular-Wine path.
The four WebGL patches are applied automatically by the v43 source manifest.
Build and validate with `--config tools/buildWine/webgl_filesystems.json`.

[`probes/wined3d-performance.c`](probes/wined3d-performance.c) checks rendered
pixels while changing fog values, shader variants and viewports, and exercises
dynamic vertex-buffer discard/no-overwrite maps. Compile it with
`i686-w64-mingw32-gcc -O2 -o performance.exe tools/buildWine/probes/wined3d-performance.c -ld3d9 -luser32`.
Run it from a fresh root with `WINE_D3D_CONFIG=renderer=gl,csmt=0`, then with
`csmt=1`. It must report 1,655 checks and zero failures. The same executable can
run through the browser's WebGL overrides; these are correctness checks, not
performance measurements.


### GDI buffer lifetime (v42, filesystem version 13)

`webgl_filesystems_v13.json` (in Git history) adds the GDI lifetime
fix to the v41 series and pins the rebuilt PE32 WineD3D. The other seven DLLs
retain their v12 hashes. The full source series replays cleanly on Wine 11.0.
The packaged DLL passes the eight-iteration, sixteen-flip regression with both
`renderer=gdi` and `webgl=1,renderer=gdi`, loaded directly from the ZIP in fresh
roots. This checks the affected GDI path; the browser graphics matrix has not
been rerun for v42. Git history retains the older configurations and their archive pins.

### September 19 review fixes (v41)

`webgl_filesystems_v11.json` (in Git history) selects the
[v41 patch series](../testing/wine/webgl-test-divergences-v41.json). It preserves
index 65535 for all indexed topologies and flat shading, handles negative base
vertices safely, and corrects DirectDraw RGB10 channel masks on top of the v40
performance build. The PE32 DLL build retains
`-msse2 -march=pentium4 -mfpmath=sse`, matching the CPU and floating-point
flags in `wine_builds.json`, along with its existing `-O3` optimization and
MinGW/Win32 configuration.

The September 19 upload matches the tested candidate byte for byte. Its
rebuilt `ddraw.dll` and `wined3d.dll` passed 7,156 focused browser checks across
all four runtime modes with zero failures or skips, plus 14 direct format
mapping checks. See the
[validation and upload record](../testing/wine/graphics-review-fixes-20260919.json).
The full Wine graphics matrix has not been rerun for v41.

To reproduce the v41 DLLs, recover their historical manifest and build from
a clean Wine checkout:

```bash
config_commit=$(git log -1 --format=%H --diff-filter=AM -- tools/buildWine/webgl_filesystems_v11.json)
git show "$config_commit:tools/buildWine/webgl_filesystems_v11.json" > /tmp/webgl-filesystems-v11.json
python3 tools/buildWine/webgl_filesystem.py build \
  --config /tmp/webgl-filesystems-v11.json \
  --work-dir /tmp/boxedwine-webgl-v41 \
  --wine-repository /path/to/wine --jobs 8
```

### Previous performance build (v40)

The [v40 series](../testing/wine/webgl-test-divergences-v40.json) added full-surface
clear, color readback loop, and lazy CPU depth synchronization improvements.
Its DLLs passed 2,118 depth and 3,014 stencil checks with zero failures or skips,
plus scheduler wake/idle checks in the
[MechWarrior 3 performance summary](../d3dToWebGL/README.md#mechwarrior-3-performance-updates).
The [September 15 packaging record](../testing/wine/graphics-performance-package-20260915.json)
retains that earlier upload's identity and targeted qualification.

### Previous SSE qualification (v39)

The [v39 qualification record](../testing/wine/graphics-sse-build-20260914.json)
covers all 56 ST JIT / MT JIT Wine graphics groups: 14,924,346 checks and zero
failures. SSE resolves the previous `D3DXQuaternionBaryCentric` failure at
`math.c:1557`; assertion, TODO and skip counts are unchanged. The comparison
uses the original v38 test executables; see [BUILD_TESTS.md](../testing/wine/BUILD_TESTS.md).

### Previous v38 candidate

`webgl_filesystems_p8_copy.json` (in Git history) pins the
previous Wine 11 candidate, `TinyCore15Wine11.0-p8-presentation.zip`. It records
the Wine source commit, eight WebGL DLL identities, GL libraries and loader
cache, and the exact full and base archive hashes. Its
[v38 patch manifest](../testing/wine/webgl-test-divergences-v38.json) selects
48 production patches and one complete Wine graphics-test adaptation.
See the [patch guide](../d3dToWebGL/README.md) for the ordered corrections and
the [graphics testing guide](../testing/wine/GRAPHICS_README.md) for the matching
baseline and ST JIT / MT JIT test commands.

Recover the historical candidate config. From the repository root in WSL:

```bash
config_commit=$(git log -1 --format=%H --diff-filter=AM -- tools/buildWine/webgl_filesystems_p8_copy.json)
git show "$config_commit:tools/buildWine/webgl_filesystems_p8_copy.json" > /tmp/webgl-filesystems-p8-copy.json
python3 tools/buildWine/webgl_filesystem.py verify-patches \
  --config /tmp/webgl-filesystems-p8-copy.json
python3 tools/buildWine/webgl_filesystem.py build \
  --config /tmp/webgl-filesystems-p8-copy.json \
  --work-dir /tmp/boxedwine-webgl-v38 \
  --wine-repository /path/to/wine --jobs 12
python3 tools/buildWine/webgl_filesystem.py validate \
  --config /tmp/webgl-filesystems-p8-copy.json --profile full-candidate \
  --filesystem /path/to/TinyCore15Wine11.0-p8-presentation.zip --write-sidecar
```

The build command produces the WebGL DLLs and Wine graphics tests in a new
work directory. The validation command checks the existing full archive,
including its exact size and hash. Use the matching Boxedwine browser runtime
with this candidate; the graphics fixes also include host-side changes.

The Explorer startup correction and WebGL DLL updates affect Wine files in
the full root. The candidate retains the published v11 base archive:
`TinyCore15WineBase.zip` contains neither `/opt/wine` nor the `.wine` prefix,
and its GL shims and loader cache are unchanged.

### v11 demo upload artifact

`webgl_filesystems_v11.json` (in Git history) pins the September 19
`TinyCore15Wine11.0.zip` upload artifact. It combines the September 15 v40
filesystem with the tested v41 `ddraw.dll` and `wined3d.dll`.
All 8,695 other archive entries and their metadata are
preserved, including the other six SSE WebGL DLLs. Every entry's contents
match the clean root used for the targeted checks above. The archive passes
CRC, PE32/import, GL library, loader cache, registry, and exact profile checks.
Its GL/EGL/GLES libraries and base archive are unchanged. Demo scripts
used this profile for that release. Current demos use `webgl_filesystems.json`;
see the [demo site instructions](../jenkins/instructions.md) for an explicit config override. GDI is a per-demo launch setting;
a separate GDI filesystem is not required.

The archive downloaded from
[`v2/11/TinyCore15Wine11.0.zip`](http://boxedwine.org/v2/11/TinyCore15Wine11.0.zip)
was verified against the tested candidate on September 19. An earlier cached
archive will fail the profile's size or SHA-256 check.

Recover the v11 manifest and validate that exact upload artifact from WSL:

```bash
config_commit=$(git log -1 --format=%H --diff-filter=AM -- tools/buildWine/webgl_filesystems_v11.json)
git show "$config_commit:tools/buildWine/webgl_filesystems_v11.json" > /tmp/webgl-filesystems-v11.json
python3 tools/buildWine/webgl_filesystem.py validate \
  --config /tmp/webgl-filesystems-v11.json --profile full-v11 \
  --filesystem /path/to/TinyCore15Wine11.0.zip --write-sidecar
```

The v11 `TinyCore15WineBase.zip` uses the same GL/EGL/GLES libraries, links,
and loader cache, without Wine or an initialized `.wine` prefix. Validate it with:

```bash
python3 tools/buildWine/webgl_filesystem.py validate \
  --config /tmp/webgl-filesystems-v11.json --profile base-v11 \
  --filesystem /path/to/TinyCore15WineBase.zip --write-sidecar
```

### Historical v3/v10 filesystems

The following commands recover the v3/v10 manifest from Git history for
historical filesystem reproduction and validation. Normal commands default to
`webgl_filesystems.json`; the historical `validate-set` command requires an
explicit `--config`.

`webgl_filesystem.py` is the pinned build, packaging, and validation command
for the Wine 11 PE32 DLL overrides used by Emscripten. Its historical
`webgl_filesystems_v3.json` recorded the exact Wine commit, ordered patch
manifest, reproducible DLL hashes, GL shim/cache hashes, and the historical v3
and v10 filesystem identities.

From WSL, recover the historical config, verify its patch inputs and perform
a clean build with:

```bash
config_commit=$(git log -1 --format=%H --diff-filter=AM -- tools/buildWine/webgl_filesystems_v3.json)
git show "$config_commit:tools/buildWine/webgl_filesystems_v3.json" > /tmp/webgl-filesystems-v3.json
python3 tools/buildWine/webgl_filesystem.py verify-patches \
  --config /tmp/webgl-filesystems-v3.json
python3 tools/buildWine/webgl_filesystem.py build \
  --config /tmp/webgl-filesystems-v3.json \
  --work-dir /tmp/boxedwine-webgl-wine11 \
  --wine-repository /path/to/wine \
  --jobs 12
```

The build checks out the pinned Wine commit in a new directory, applies all
eleven patches in manifest order, runs `git diff --check`, builds only Wine's
native tool dependencies, and then builds the eight DLLs and five Wine
graphics tests. The Wine-side build maps source paths to `/usr/src/wine`,
uses the pinned commit time for `__DATE__` / `__TIME__`, and disables PE
linker timestamps, so different checkout directories produce byte-identical
outputs. The command rejects non-PE32 files, Wine builtin/placeholder files,
missing imports, and hashes that differ from the manifest.

Create a new candidate without modifying its input ZIP:

```bash
python3 tools/buildWine/webgl_filesystem.py package \
  --config /tmp/webgl-filesystems-v3.json \
  --input /path/to/boxedwine.3.zip \
  --dll-dir /tmp/boxedwine-webgl-wine11/wine-build/boxedwine-webgl-dlls \
  --output /tmp/candidate/boxedwine.3.zip
```

The output and its `.manifest.json` sidecar must not already exist. Packaging
updates all eight files below
`home/username/.wine/drive_c/webgl/`, preserves the rest of the root, and
validates the result before publishing it.

Validate the complete installed set and write final sidecars with:

```bash
python3 tools/buildWine/webgl_filesystem.py validate-set \
  --config /tmp/webgl-filesystems-v3.json \
  --normal /path/to/boxedwine.3.zip \
  --gdi /path/to/boxedwine.gdi.3.zip \
  --full /path/to/TinyCore15Wine11.0-v10-candidate.zip \
  --base /path/to/TinyCore15WineBase-v10-candidate.zip \
  --report /tmp/webgl-v3-v10-validation.json \
  --write-sidecars
```

This performs full ZIP CRC validation; verifies the DLLs, GL libraries,
`.link` targets, and `ld.so.cache`; requires normal v3 and full v10 to be
byte-identical; requires GDI v3 to differ only at `user.reg`; and confirms
that the v10 base has no Wine/WebGL DLL payload.

## Quick Start

From this directory:

```bash
python3 build_wine.py wine-11.0
```

Useful options:

```bash
python3 build_wine.py wine-11.0 --jobs 12
python3 build_wine.py wine-11.0 --config wine_builds.json
python3 build_wine.py wine-11.0 --skip-env-check
python3 build_wine.py wine-11.0 --skip-wineboot
```

The output is written as:

```text
Wine-<version>.zip
```

For example:

```text
Wine-11.0.zip
```

The script cleans its temporary build outputs at startup, but it leaves the completed Wine source/build tree afterward so build failures can be inspected.

## What The Script Does

The build is driven by `wine_builds.json`.

Wine 11.0 includes `wine11_explorer_startup_timeout.patch`, which allows up to
two minutes for Explorer to become ready during cold emulated startup. The
wait ends as soon as Explorer becomes idle or exits. This avoids selecting a
display driver before Explorer has initialized the desktop; it does not add
a fixed startup delay.

At a high level, the script:

1. Checks that the host environment has the commands and Debian packages needed for a 32-bit Wine build.
2. Downloads or validates the configured base filesystem zip.
3. Fetches or updates the Wine source checkout.
4. Checks out the requested Wine git tag.
5. Applies configured patches, cherry-picks, and reverts that match the requested Wine version.
6. Regenerates Wine bitmap TTF fonts when Wine's font sources are present.
7. Configures Wine with the configured compiler, linker, and `./configure` flags.
8. Builds Wine and installs it into a staging directory under `/opt/wine`.
9. Validates Wine `config.log` to make sure required features were really enabled.
10. Packages the staged `/opt/wine` files into the base filesystem zip.
11. Builds the native Linux Boxedwine binary.
12. Runs Boxedwine with a fresh temporary root and launches `/opt/wine/bin/wineboot -u`.
13. Disables Wine's X11 window-manager decoration/control settings in the generated registry.
14. Copies the initialized `/home/username/.wine` tree into the output zip.

The final zip includes:

```text
/opt/wine
/home/username/.wine
/wineVersion.txt
/name.txt
/build.txt
```

For a Wine-only build, `changes.txt` and `version.txt` come from the base
filesystem and are preserved. The complete-filesystem builder replaces them
with the revision and changelog declared in `filesystem_wine11.json`.

## Base Filesystem Handling

`wine_builds.json` points at the current base filesystem:

```json
"base_filesystem": {
  "url": "https://boxedwine.org/v2/11/TinyCore15WineBase.zip",
  "filename": "TinyCore15WineBase.zip",
  "size": 70212286,
  "sha256": "84b623a3d4fb303728915e871ed2af95ce2ba10203c68b2dd3e596534e61108a"
}
```

If `TinyCore15WineBase.zip` already exists locally, the script verifies that it is a valid zip and that it matches the configured size and SHA-256. If the file is stale, such as an older v5 base with the same filename, it is downloaded again before packaging.

Upload the exact validated v11 base ZIP to that URL before running builds that
download it. Older copies at the same URL will fail the size/hash check.

If a config does not provide `size` or `sha256`, the script tries a remote `HEAD` request and compares `Content-Length` as a fallback.

## Wine Configuration

The default Wine build is a 32-bit Unix-style Wine build for Boxedwine:

```json
"cc": "gcc -m32",
"cxx": "g++ -m32",
"ld": "ld -m elf_i386",
"targetflags": "-m32",
"configure_args": [
  "--with-oss",
  "--with-opengl",
  "--with-vulkan",
  "--without-mingw",
  "--without-wayland",
  "--prefix=/opt/wine",
  "--disable-tests"
]
```

`--without-mingw` disables MinGW/PE Wine builds. This keeps the Wine filesystem closer to older Boxedwine filesystems. The script still builds Wine's generated `i386-windows` fake modules, but it does not require or run `i686-w64-mingw32-strip` in this default mode.

Required Wine features are listed in `required_config_checks`. After `./configure`, the script reads `config.log` and fails if key Boxedwine features such as FreeType, OpenGL, Vulkan, GnuTLS, GStreamer, SDL2, fontconfig, or OSS support were not enabled.

## Patches And Backports

Patches and release-specific operations live in `wine_builds.json` under `operations`.

Supported operations:

```json
{ "apply_patch": "file.patch" }
{ "cherry_pick": "commit_hash" }
{ "revert": "commit_hash" }
```

Operations can be limited to a Wine version range:

```json
{
  "when": { "min": "9.3", "max": "10.8" },
  "cherry_pick": "6fee37c2b6eb486ae60d6af4dd6e45549be0b624",
  "reason": "Backport Wine fix used by previous Boxedwine 9.x and 10.x builds"
}
```

Patch files live in `patches/`. On WSL, if the Boxedwine checkout is on a Windows filesystem and patch files have CRLF line endings, the script normalizes those patch files into `tmp_patches/` before applying them.

## Debian Packages

On a new Debian or WSL environment, enable i386 packages first:

```bash
sudo dpkg --add-architecture i386
sudo apt update
```

Install the packages used by the default `--without-mingw` build:

```bash
sudo apt install \
  build-essential \
  git \
  gcc-multilib \
  g++-multilib \
  libc6-dev-i386 \
  libx11-dev:i386 \
  libxext-dev:i386 \
  libxrender-dev:i386 \
  libxrandr-dev:i386 \
  libxi-dev:i386 \
  libxcursor-dev:i386 \
  libxinerama-dev:i386 \
  libxxf86vm-dev:i386 \
  libfreetype-dev:i386 \
  libgl-dev:i386 \
  libegl-dev:i386 \
  libvulkan-dev:i386 \
  libgnutls28-dev:i386 \
  libgstreamer1.0-dev:i386 \
  libgstreamer-plugins-base1.0-dev:i386 \
  libsdl2-dev:i386 \
  libfontconfig-dev:i386 \
  pkg-config \
  flex \
  bison \
  fontforge \
  gettext \
  libsdl2-dev \
  libssl-dev \
  libminizip-dev \
  libcurl4-openssl-dev \
  zlib1g-dev \
  libgl-dev
```

The non-`:i386` SDL/OpenSSL/minizip/curl/zlib/OpenGL packages are for building the native Linux Boxedwine binary that runs `wineboot`. The `:i386` packages are for Wine itself.

The complete-filesystem builder also needs `gcc-mingw-w64-i686` for the WebGL
build and the URI smoke-test executable.

### Backend policy

The default configure options target Boxedwine's emulated devices, not the
hardware visible on the Linux build host. Explicitly disabling these backends
also prevents installed development packages from accidentally enabling them:

| Option | Reason |
| --- | --- |
| `--without-capi` | No ISDN/CAPI device support. |
| `--without-gphoto` | No host digital-camera access. |
| `--without-sane` | No scanner backend. |
| `--without-v4l2` | No video-capture devices. |
| `--without-usb` | No USB device passthrough. Synthetic USB mouse sysfs entries are not libusb support. |
| `--without-udev` | No host udev device discovery or raw HID passthrough. |
| `--without-dbus` | No host D-Bus/BlueZ service bridge, including Wine's Bluetooth backend. |
| `--without-pcsclite` | No PC/SC daemon or smart-card reader passthrough. |
| `--without-pcap` | No Linux `AF_PACKET` socket support for live packet capture. |
| `--without-opencl` | The supplied runtime has no OpenCL implementation and Boxedwine has no OpenCL host bridge. A separately packaged CPU implementation would need its own validation. |

SDL controller support remains enabled, along with OSS sound, X11, OpenGL,
Vulkan, GStreamer, and TLS. Disabling the hardware backends does not remove
general Windows input APIs or file-based image/media decoding. Existing CUPS,
ALSA, PulseAudio, and Wayland exclusions remain unchanged.

This policy is based on Wine 11's `configure.ac` and backend sources, Boxedwine's
device registration in `source/sdl/startupArgs.cpp`, the synthetic USB tree in
`source/kernel/sys/sysmouse.cpp`, and socket dispatch in
`source/kernel/ksocket.cpp`. `AF_UNIX` sockets are implemented within the guest;
they do not provide connections to host device-service daemons.

If you remove `--without-mingw` and want MinGW PE Wine builds, also install:

```bash
sudo apt install binutils-mingw-w64-i686
```

The environment checker prints a package hint if it finds missing commands or common missing 32-bit compile/link support.

## OSS Sound Header

The default config uses `--with-oss`. The script stages the OSS header from:

```text
oss/soundcard.h
```

into `tmp_oss/` and sets `OSSLIBDIR` for Wine configure. If `--with-oss` is enabled and the header is missing, the script fails before rebuilding Wine.

### OSS format negotiation

The [Wine 11 OSS patch](patches/wine11_oss_stream_format.patch) preserves
`S_FALSE` for a format query that finds a closest match. When opening a
stream, Wine must return `AUDCLNT_E_UNSUPPORTED_FORMAT` in that case so
WinMM can convert the samples to a supported format.

Build the [waveOut probe](probes/oss-wave-format.c) with the command in its
header and run it in the web player. With the default 11025 Hz limit, the
22050 and 44100 Hz rows should report `query=32 direct=32 mapped=0`.
With `audioFreq=22050`, the 22050 Hz row should report all zeros.
Both runs should end with `OSS_WAVE_RESULT PASS`.

For a playback check, launch Spherejongg without `audioFreq` in a fresh
browser profile. The two 22050 Hz voices should play at normal speed on
the 11025 Hz device. “Please wait” lasts about 0.61 seconds and “Welcome
to Spherejongg” about 1.08 seconds.

## Output And Diagnostics

The script writes `build.txt` into the output filesystem. It records:

- requested Wine tag
- Wine version
- base filesystem name
- output zip name
- git operations
- configure environment and command
- build/install commands

Common temporary paths:

```text
wine-git/       Wine source and build tree
tmp_install/    staged filesystem overlay
tmp_root/       temporary Boxedwine root for wineboot
tmp_patches/    CRLF-normalized patch files
tmp_oss/        staged OSS header tree
```

These paths are cleaned at the start of each run as needed, but the Wine build tree remains after the run for inspection.

## DirectMusic ADPCM playback

Rise of Nations uses 22.05 kHz Microsoft ADPCM waves for its soundtrack,
voices and effects. DirectSound rejects the compressed format with
`E_NOTIMPL`. The [DirectMusic patch](patches/wine11_dmusic_adpcm.patch)
uses Wine's existing ACM codec to decode each wave into a 16-bit PCM buffer
at the original sample rate and channel count. Rebuild `dmime.dll.so`,
`dmusic.dll.so` and `dswave.dll.so` together because they share
`dlls/dmusic/wave.c`.

Build the [ADPCM probe](probes/dmusic-adpcm.c) using its header command.
It downloads silent mono and stereo blocks to a DirectMusic audio path.
Check the track result directly because Wine's segment download can return
success even when a track fails. Both cases should return zero. Revision 68
returns `0x80004001` for both. For a game check, enable sound, open Solo Game
and return to the main menu. Check the music and button sounds. With
`WINEDEBUG=+dmusic`, successful conversions log `ADPCM decoded`.

## DirectShow renderer windows

Rise of Nations disconnects the video renderer and sends its menu movie to
a sample grabber. Wine 11 still initializes the disconnected renderer when
the graph starts. Showing its empty window takes focus from the game and
causes the fullscreen Direct3D 8 device to lose access to the display.

The [Quartz patch](patches/wine11_quartz_disconnected_autoshow.patch) checks
the input connection before the classic renderer, VMR7 or VMR9 automatically
shows its window. Rebuild `dlls/quartz/quartz.dll.so` for both filesystems.

Build the [window visibility probe](probes/quartz-autoshow.c) with the
command in its header and run it under Boxedwine. Each renderer should report
zero failures. The unpatched build shows all three windows during Pause and
leaves them visible during Run. For connected playback, run the
[ASF graph probe](probes/movies-writer-stub/reader-graph-probe.c) with a
short WMV containing audio and video. Check that the renderer appears and
both passes report a completion event.

For the game test, keep `art/iface_bg_movie.wmv` in place, set
`FullScreen=1` and `BackVidAsSlideShow=0` in the test profile's `rise2.ini`,
and start `rise.exe`. Verify the moving background, open Solo Game and
return to the main menu. The initial profile prompt appears on first launch.

## DirectShow movie shutdown

Skipping the System Shock 2 intro can leave a Wine 11 output thread waiting
for a buffer while Stop waits for that thread to exit. The
[GStreamer patch](patches/wine11_gstreamer_stop_streams.patch) disables all
connected streams before joining any output thread. Disabling a stream wakes
both readers and writers. A cancelled read during Stop must not send an
end-of-stream notification. Rebuild both `winegstreamer.dll.so` and
`winegstreamer.so` for each filesystem.

From a configured 32-bit Wine build directory, set `src` to the absolute Wine
source path and `probes` to this directory's `probes` folder. Build the
[blocked reader test](probes/gstreamer-stop.c) using the i386 development files.

```sh
export PKG_CONFIG_LIBDIR=/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig
gcc -m32 -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -D__WINESRC__ -DWINE_UNIX_LIB -Iinclude -I"$src/include" \
    -I"$src/dlls/winegstreamer" -Idlls/winegstreamer \
    "$probes/gstreamer-stop.c" -o gstreamer-stop $(pkg-config --cflags --libs gstreamer-1.0)
timeout 5s ./gstreamer-stop
```

Stock Wine 11.0 times out. The patched parser should cancel 1,000 reads.
Also run the [AVI probe](probes/avi-playback.c) and the unmodified System
Shock 2 browser recording in single-threaded mode through the exit summary.

## Unmanaged X11 window stacking

Wine 11 uses `wine11_x11_unmanaged_stacking.patch` for both the server's
owned-window order and its presentation on unmanaged X11 desktops. Rebuild
and package `wineserver` and `winex11.so` together for the main and web
filesystems. The engine must support `XQueryTree` and sibling-relative
stacking. Run the [owned-window stacking regression](probes/x11-owned-stacking.md)
and the Real Deal, SimTower and Diablo II install and play scripts.

## Foreground activation and dialog captions

In Diablo II, Video Test can open its results window before the installer
processes a request to activate Readme. Readme then becomes active on its
own thread while Video Test has the foreground. When Video Test exits, the
foreground changes but the installer's active window stays the same. Wine
can leave Readme's caption gray even though the Yes button has keyboard
focus. Clicking the title bar requests the foreground it already has.

The [Wine 11 foreground patch](patches/wine11_win32u_foreground_caption.patch)
sends the missing `WM_NCACTIVATE` on that handoff. Rebuild `win32u.so` for
each filesystem. Keep the active-caption check in the Diablo II recording.

Build the [two-thread probe](probes/foreground-caption.c) from this directory
and run it on an isolated desktop with a fresh Wine prefix or Boxedwine root.

```sh
i686-w64-mingw32-gcc -O1 -Wall -Wextra -Werror -fno-stack-protector \
    -nostdlib -mwindows -Wl,--entry,_entry probes/foreground-caption.c \
    -o foreground.exe -luser32 -lkernel32
```

Check `C:\foreground.log` for `checks=6 failures=0`. Both the helper and the
dialog thread request the foreground. Each handoff should activate the
caption once, with no second `WM_ACTIVATE`. Stock Wine 11.0 and 12.0-rc2
under unmanaged X11 and filesystem 63 fail four checks.

## D3D10 Partial Stream Output

Wine 11.0's OpenGL shader backend skips partial stream-output fields when a
rasterizer stream is selected. D3D10 selects stream zero even for draws that
only update simulation buffers. Vantage's first graphics test requests these
fields and logs `Unsupported component range` followed by `No varyings to
record, disabling transform feedback`; its boat tarp stays flat.

`wine11_wined3d_partial_stream_output.patch` declares separate float/vector
varyings for the requested components while retaining the normal rasterizer
outputs. Full-vector captures and the existing no-rasterizer path are unchanged.

Build `probes/d3d10_partial_stream_output.cpp` from an x86 Visual Studio developer
prompt:

```bat
cl /EHsc /O2 /MT probes\d3d10_partial_stream_output.cpp /link d3d10.lib d3dcompiler.lib
```

Run the executable natively and through Boxedwine `/bin/wine`. It must report
eight `PASS` lines and `D3D10 SO failures=0`. The probe checks pass-through and
explicit geometry shaders, partial fields, reordered fields and gaps,
simultaneous capture and rasterization, and 16 repeated simulation passes.
On Windows with build 90 and filesystem 19, the original Wine module fails five
checks; the patched module and native D3D10 pass all eight. Check the guest
markers, since Boxedwine's process exit code alone does not report probe failure.
The same build and filesystem were checked visually in Vantage GT1: the original
module leaves a flat roof over the boat, while the patched module produces a
folded tarp draped over it. The partial-field and disabled-transform-feedback
warnings also disappear from the scene log.
