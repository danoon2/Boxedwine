# BoxedWineRunner

Build and run the regression tests with Java 11 or newer:

```text
java tools/automation/BoxedWineRunner/Build.java tools/automation/BoxedWineRunner automation-runner/bin/BoxedWineRunner.jar --test
```

Run this command from the repository root. The Java installation must include
`jdk.compiler`; separate `javac` and `jar` commands are not needed in `PATH`.
Omit `--test` to only build the JAR. The runner uses Java 8 APIs and bytecode.

Jenkins builds and tests this JAR from the current checkout, then distributes it
to the native automation workers over the JAR bundled in the asset archive.
Recordings and screenshot references come directly from the asset bundle.

Pass `-attempts 1` before the filesystem argument to run each case once and
retain any failed attempt as a failure. The default for local runs is three
total attempts. Jenkins also allows three total attempts for native and browser
demo cases (`-attempts 3` and `--retries 3` respectively). Every failed attempt
keeps its diagnostics, even when a later attempt passes. Cinebench uses one
attempt. A build that needs a demo retry does not qualify as a clean first-attempt run.

Pass `-exclusive-tests 3dmark06` before the filesystem argument to reserve the
native runner for that app's complete install/play sequence and any retries.
Other apps retain their usual concurrency. The option accepts comma-separated
app directory names and rejects missing, duplicate or unknown names. It applies
within one runner invocation. Jenkins uses it only for 3DMark06 on Linux
ARM64 to limit peak memory use. The same attempt limit and diagnostics apply.

The current bundle, `automation105.zip`, contains 57 native app recordings plus the
separate native Cinebench benchmark. Browser automation covers 51 apps. Alice,
Alone in the Dark and Cities in Motion use native OpenGL and are native-only;
MechCommander2 also remains native-only because of its browser cinematic
transition problem. vkQuake uses native Vulkan and is native-only. 3DMark05
checks three original image-quality scenes on native and browser targets.
3DMark06 checks four original image-quality scenes on native targets only.
Monkey Island's quit-dialog comparison excludes the animated background.
MechCommander2 compares the selected unit's name outside the moving health bar.
Force Commander's Windows ARM recording recovers the pause menu until the
paused-world checkpoint matches. The bundle includes Force Commander browser
profiles and native recovery for Movies and Steel Soldiers. F16 uses a separate
registry import to disable its
Wine audio device during automation; its original mixer scheduling issue
remains unresolved. Movies' Asahi recording uses Escape to skip its intro.
MechWarrior3 waits for the pilot-entry dialog, and its Adreno and Asahi
recordings realign the relative cursor before leaving the mission. Descent3's
Metal recording retries its final quit key; vkQuake's Mesa and Metal portal
comparisons exclude the unstable right edge. WinTrek recovers the briefing dismissal.
Steel Soldiers' Windows browser recording checks both the paused and resumed
states and holds its unpause key for two seconds. Automation97 retains that
automation94 change and automation95's independent cyan-sky and green-ground
checks for Bang! Bang! All original demo files are retained. Automation97 adds
the qualified 3DMark03 `webgl-asahi` browser profile for Linux ARM64, with exact
Wings and Nature renderer references. Its ST and JIT recordings pass; a separate
intermittent ST startup stall remains unresolved.
Automation97 through automation99 retained automation96's runner and filesystem pin at revision 58.
Automation98 changes System Shock 2's installer recording to install Indeo
instead of skipping it. It checks the codec welcome, license, component and
browser-plugin dialogs, the successful installation message, and the final
installer page. Setup exits normally; the old cancel/resume sequence is removed.
The base recording and all four native profiles use this flow. Clean Windows
Win32 and x64 runs passed with the owned-dialog stacking fix, including all eight
unchanged gameplay checkpoints through the 3D training scene. Both roots contained
the installed and registered `ir50_32.dll`. Linux ARM64/Asahi also passed a clean
run after fixing zero-count MMX/SSE immediate right shifts in the ARM64 JIT;
the original engine passed installation but failed at gameplay startup.
The recordings are unchanged. Other platforms have not been rerun for this
change. Windows 98 installation, XP gameplay and the audio arguments are retained.
Windows qualification is recorded in `automation/provenance/release98.json`;
the later ARM64 evidence is in `tmp/system-shock-indeo/arm-fixed-results/validation.json`.
Jenkins uses the checkout's Wine filesystem pin independently of this asset bundle.

Automation99 accepts either stacking order of Diablo II's Video Test and Readme
dialogs. The video-test comparison uses its identifying instructions, which
remain visible above the Readme prompt. The existing Run Test button click is
also unobstructed in either order. All eight installer screenshot gates, input
actions, timing and thresholds are retained, including successful video-test
completion and Readme dismissal. Only this comparison rectangle and its exact
reference crop change in the base recording and all four native profiles.
Game files, gameplay recordings and other applications remain unchanged.
Linux x86_64/native-intel qualification passed ten fresh installs without retries,
three explicit Readme-front cases and one Video-Test-front case. A complete
install/play run also passed with the existing CI engine and filesystem61.
Other platforms and browser targets were not executed for this recording change.
Rebuild automation99 from the pinned automation98 ZIP with Python and Pillow:

```text
python tools/automation/BoxedWineRunner/fix_diablo2_dialog_order.py automation98.zip automation99.zip --qualification qualification.json
```

The archive preserves the previous validation record under `automation/provenance/`
and records the new qualification in `automation/provenance/diablo2-dialog-order.json`.
Both runners use the packaged scripts and images; original demo files are
unchanged. See the [qualification notes](../../jenkins/instructions.md).

Automation100 extends MechCommander 2's Adreno Load recovery to the base,
Asahi, Intel, Metal and NVIDIA recordings. After the original click and wait,
the runner retries Load every five seconds only until the mission HUD matches.
It stops retrying before unit selection. All comparison images and game files
are unchanged. The refreshed runner and launchers use the bundled filesystem
64 pin at `/v2/26R2/` for standalone runs.

To rebuild, supply the pinned automation99 ZIP, the built runner JAR and the
qualification results as JSON. The packager checks the source digest and
verifies the preserved files against the original archive.

```text
python tools/automation/BoxedWineRunner/fix_mc2_load.py automation99.zip automation100.zip --runner BoxedWineRunner.jar --qualification qualification.json
```

Automation101 pins filesystem 65 at `/v2/26R2/` for standalone runs. It
changes the Steel Soldiers `webgl-metal` play recording
and adds its Pause reference. The base can be visible while the game is
paused. Wait for the Pause label, hold P for two seconds to resume, restore
the 500 ms press duration and require the gameplay HUD before Escape.
Rebuild from automation100 with the Mac run results as JSON.

```text
python tools/automation/BoxedWineRunner/fix_steel_soldiers.py automation100.zip automation101.zip --runner BoxedWineRunner.jar --qualification steel-results.json
```

The published standalone automation102 archive uses filesystem 66 at `/v2/26R2/`
for Wine's MIDI stream fix. All recordings, references and the Java runner
are unchanged. Reuse the runner from automation101 when repackaging.

```text
python tools/automation/BoxedWineRunner/package_assets.py automation101.zip automation102.zip --runner BoxedWineRunner.jar
```

Automation103 pins filesystem 67 at `/v2/26R2/` for the Wine OSS audio fix.
It reuses the runner, recordings and references from automation102.

```text
python tools/automation/BoxedWineRunner/package_assets.py automation102.zip automation103.zip --runner BoxedWineRunner.jar
```

Jenkins on master uses the checkout's filesystem 73 pin at `/v2/73/` for
both native and browser automation. The standalone automation104 archive
retains the automation103 pin. To use revision 73 with that archive, copy
the checkout's `filesystem.properties` into the extracted `automation/` directory.

Automation104 gives Tropico's installer 600 seconds to finish copying files.
It restores the 300-second timeout before the next input. The new 3DMark2001
`webgl-asahi` profile uses the existing WebGL recordings with four reference
images from the Linux ARM64 M1. It keeps the same crop rectangles and comparison
thresholds. Use the automation103 runner and the capture record for these images.

```text
python tools/automation/BoxedWineRunner/fix_linux_arm.py automation103.zip automation104.zip --runner BoxedWineRunner.jar --qualification capture.json
```

Automation105 pins filesystem 73 for standalone runs. After the ARM64 x87
rounding correction, 3DMark2001's second image-quality scene matches the
existing x86 NVIDIA reference on Metal, Adreno and Asahi. The new recordings
use a copy of that reference named `quality2-x87.png`. The original images,
crop rectangles, input and comparison thresholds are unchanged. Reuse the
automation104 runner and supply the comparison and playback results as JSON.

```text
python tools/automation/BoxedWineRunner/fix_arm_x87.py automation104.zip automation105.zip --runner BoxedWineRunner.jar --qualification capture.json
```

## Native graphics recordings

`automation51.zip` adds Movies. Its `automation.properties` selects
`graphics=opengl` and `overlay=files/game.zip`. The runner mounts that unchanged
installed overlay, retains the pinned filesystem's original GL settings instead
of copying the GDI test registry, and uses a hidden window for native OpenGL.
Each attempt still receives a fresh writable root.

Vulkan recordings select `graphics=vulkan`. They use the same hidden-window,
original-registry and explicit profile handling as OpenGL recordings. Vulkan
apps require a native Vulkan driver; this mode does not enable browser support.
The Mac automation target enables Vulkan in all configurations and bundles the
MoltenVK version pinned in `resources/moltenvk.lock.json`. Its build verifies
that dependency before linking and signs the bundled library with the app.

Pass `-graphics-profile native-intel`, `native-adreno`, `native-asahi` or
`native-nvidia` before the filesystem argument to select the packaged
`profiles/<name>/play` recording. NVIDIA is the local default. Jenkins
defaults to Intel for Windows x86/x64; NVIDIA workers set the node environment
variable `BOXEDWINE_NATIVE_GRAPHICS_PROFILE=native-nvidia`. Windows ARM64 uses
Adreno, and Linux ARM64 uses Asahi. Linux x64 selects `native-mesa,native-intel`,
using a dedicated Mesa profile when supplied and retaining Intel fallback for existing demos.
macOS selects `native-metal,native-asahi`: a dedicated
Metal profile when the app provides one, otherwise its qualified shared Asahi
profile. Comma-separated profiles are tried in order. Once a profile directory
is selected, a missing phase fails instead of mixing recordings across profiles.
Missing GL recordings fail; ordinary GDI recordings keep their existing paths.

Jenkins runs native macOS automation on the `Mac M4` worker. The `Mac M4 Pro`
worker reports an Apple M4 Max GPU and renders different pixels in the native
3DMark image-quality checks. Qualify the full set of Metal references on any
additional GPU before using it for this stage. Both Macs remain eligible for
unit tests, packaging and browser automation.

For a verified platform limitation, an app's `automation.properties` can declare
`unsupported.native-metal=Requires D3D10 feature level 10_0; this driver exposes 9_3`.
The runner checks this alongside profile directories, in the requested profile
order. An explicit limitation stops fallback and prints `SKIP` with its reason;
it neither launches the app nor removes its existing writable root. Diagnostics
record `status=skipped`, `executable`, `graphicsProfile` and `reason` in the app's
first attempt. The executable identifies separate Win32 and Win64 invocations
that share an archive directory.
This is not a passed recording. Missing profiles and phases still fail. Empty
reasons, invalid profile names, GDI exclusions, and profiles that have both
recordings and an unsupported declaration are errors.
Linux runs also source `tools/jenkins/opengl-automation-env.sh` for desktop GL
access; the helper is included in Jenkins' runner stash.

## Native filesystem

Native automation downloads the **full** filesystem pinned by URL, byte count,
and SHA-256 in [filesystem.properties](filesystem.properties). Browser app
automation shares this full filesystem pin to preserve recorded installer flows,
including Gecko and file associations; see
[`../../jenkins/instructions.md`](../../jenkins/instructions.md#browser-app-automation).

`automation42.zip` contains no filesystem. Jenkins runs this command inside
`automation/` after extracting the bundle and unstashing the runner and pin:

```text
java -cp bin/BoxedWineRunner.jar boxedwine.org.PrepareFilesystem filesystem.properties ../automation-filesystems fs
```

The preparer verifies cached downloads on every use, retries failed downloads,
and stages the exact published bytes as `fs/fs.zip`. Its checksum-addressed cache
lives outside `automation/`, so refreshing scripts does not discard the download.
A download or verification failure stops preparation; there is no fallback to
the bundled filesystem.

Public downloads require HTTPS. Hash-pinned LAN mirrors can use HTTP with a
literal private or loopback IPv4 address (10/8, 172.16/12, 192.168/16 or 127/8).
HTTP redirects and hostname aliases are rejected. Size and SHA-256 verification
remain mandatory for both transports. Jenkins distributes the current preparer
with its runner stash, so this change does not require repacking app assets.

It also reads `home/username/.wine/user.reg` from the downloaded ZIP and writes
`fs/user.reg`, preserving other registry values while applying automation32's
existing settings:

```text
[Software\\Wine\\Direct3D]
"VideoMemorySize"="256"
"DirectDrawRenderer"="gdi"
"renderer"="gdi"
```

No mouse override is added. The old bundle's `MouseWarpOverride=enable` selects
[Wine 11's default behavior](https://github.com/wine-mirror/wine/blob/wine-11.0/dlls/dinput/mouse.c#L491-L507);
the preparer leaves the source's input settings alone.

Pass `-user-reg fs/user.reg` **before** the filesystem and script arguments for
both functional and Cinebench runs. The runner copies that registry into every
fresh writable test root, including retries. The downloaded ZIP stays unchanged.
For example, from `automation/`:

```text
java -jar bin/BoxedWineRunner.jar -user-reg fs/user.reg /absolute/path/to/automation/fs/fs.zip /absolute/path/to/automation/scripts /absolute/path/to/boxedwine -nosound -novideo
```

To advance native Wine, update the three fields in `filesystem.properties` from
the final full ZIP and qualify the automation workers. Follow the
[filesystem release checklist](../../buildWine/RELEASING.md). Updating Wine no longer
requires repackaging the automation asset bundle for Jenkins. The bundled
`runAll.bat`, `runall.sh`, and Cinebench launchers prepare the full pinned ZIP
and pass `-user-reg` automatically. For manual runs, update the extracted
`filesystem.properties` when advancing Wine.

## Packaging automation assets

Use Python 3.11+ and the tested runner to create a new bundle:

```text
python3 tools/automation/BoxedWineRunner/package_assets.py automation42.zip automation43.zip --runner automation-runner/bin/BoxedWineRunner.jar
```

The output must not already exist. The packager removes `automation/fs/`, embeds
the current runner, filesystem pin and launchers from `bundle/`, and verifies
all retained files byte-for-byte along with ZIP CRCs. App files, recordings,
screenshots, and other assets stay unchanged. Update recordings in the asset
archive before repackaging; the runner and Jenkins apply no recording patches.
Earlier README/validation files are preserved under `automation/provenance/`;
the new validation record describes packaging.
It also writes SHA-256 and validation sidecars next to the archive.

Run the packaging and Unix launcher checks with
`python3 -m unittest discover -s tools/automation/BoxedWineRunner -p test_package_assets.py`.

Publish the new archive before using its updated Jenkins URLs. Keep older
bundles available for jobs pinned to earlier revisions.

## Runner behavior and tests

Each child process has a 30-minute timeout, configurable with
`-Dboxedwine.runner.timeout.seconds=SECONDS` before `-jar`. Failed scripts get
three attempts. The suite waits for every queued app, with no additional
one-hour limit on the worker pool. Worker exceptions and failed output readers
make the runner exit with a nonzero status after the other apps finish. Jenkins
does not retry the entire app suite; a failed app keeps its three attempts and
does not cause successful apps to run again. Cinebench's separate retry policy
is unchanged.

Captured output keeps the most recent 4,096 lines, up to 512 Ki characters,
with individual lines limited to 8,192 characters. A notice reports discarded
or truncated output. `-v` still streams output to the console. This prevents a
repeated native error from exhausting the Java heap while retaining the end of
the failure log.

Every invocation creates a separate `automation-results/run-*/` directory in
the runner's working directory. Each app/attempt/phase retains its command,
bounded console log, exit status, elapsed time, and failed screenshots. A later
successful retry does not remove those diagnostics. Jenkins archives them even
when the stage succeeds or fails, including separate Win32 and Win64 invocations.

The invocation's `run.properties` records its planned cases, executable, profile,
and Jenkins `BUILD_TAG` (empty outside Jenkins). Each app's `case.properties`
atomically records its number of started attempts and `incomplete`, `passed`,
`failed`, or `skipped` status. It stays incomplete if the runner is killed. These
records support Jenkins retry trends and per-build details without counting
individual install/play phases or reusing another build's results. Successful
retries remain successful tests, and the attempt limit is unchanged.

The regression tests run with a 32 MiB heap and cover verified filesystem cache
reuse, corrupt downloads, registry presets, unchanged ZIP bytes, fresh test
roots, large output streams, oversized lines, reader failures, and runner failures.
Filesystem tests use local fixtures and make no network requests. On POSIX hosts they also
check successful execution, retries, worker exceptions, and timeout cleanup
using mock executables; they do not require Wine or a Boxedwine build.
