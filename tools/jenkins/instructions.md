# Native Windows Emscripten browser workers

Windows can join the app automation pool without WSL or a local Emscripten SDK.
The Linux compiler still produces ST, MT, JIT and MT JIT once; Windows unstashes
those same JavaScript/Wasm files and runs the Python harness in headless Chrome.

Give a Windows browser worker the **emscriptenAutomation** label in addition to
its existing native label. Do not add the `emscripten` label: that also selects
Unix-only compilation and unit-test tasks. App worker discovery accepts
`emscripten || emscriptenAutomation`; compiler/unit-test placement is unchanged.
The current Linux/macOS-only app restrictions remain in effect, leaving 158 of
202 app/mode cases eligible on Windows. Broaden restrictions only after separate
qualification of those apps.

Install native Chrome, Java for the Jenkins agent, and a stable Python runtime.
Set node environment variable `BOXEDWINE_PYTHON` to its `python.exe`; the Windows
launcher uses this path directly and supports spaces. It otherwise uses `python`
from the agent's PATH. Avoid depending on a Microsoft Store execution alias or
Codex's private Python installation. On Windows Nvidia the qualified runtime is
`C:\jenkins_slave\tools\python-3.14.10\python.exe`, extracted from the official
[Python 3.14.10 x64 runtime](https://www.python.org/ftp/python/3.14.10/python-3.14.10-amd64.zip)
with SHA-256 `cc28026a650970cc1570bb127312f1f9634eb67abfe157ae6ca1acbbc627d091`.
No additional Python packages are required. This does not change global PATH.

`run-emscripten-worker.ps1` provides `resources`, `prepare`, and `case` actions.
It enables UTF-8 Python I/O and returns Python's exit code. The same dispatcher,
case timeouts, three-attempt limit, JUnit/archive handling, and retry reporting
are used on Unix and Windows. Native NVIDIA/Intel recording settings are separate
from browser profiles; the manifest already selects Windows browser recordings.

Workers that acquire an executor after their eligible cases have been claimed
skip setup. Before downloading assets, Jenkins compares free space with the
estimated cache growth in the worker's archived `resources.json`. This includes
missing or differently sized downloads and, for an unprepared cache, one
additional asset archive's worth of space for app overlays. If space is short,
other eligible workers can claim those cases. Preparation errors and any cases
left unclaimed still fail the build.

Windows capacity uses `GlobalMemoryStatusEx` and the existing CPU/RAM formula:
minimum of half the logical CPUs plus one and one slot per 4 GiB, at least one.
This PC's 28 logical CPUs and approximately 96 GiB compute 15 slots. A node can
reduce that number with `BOXEDWINE_EMSCRIPTEN_MAX_SLOTS` (positive integer; it
cannot raise the CPU/RAM ceiling). Windows Nvidia is configured for **8** after
the 15-slot qualification exposed Chrome shutdown stalls and installer timing
failures despite ample free memory. Keep one Jenkins executor: the browser stage reserves it and manages its internal pool,
preventing native/Cinebench work from sharing this machine at the same time.

Local qualification on Windows Nvidia (December 7, 2026) passed all 158 eligible
cases using build 80's verified runtimes, automation93 and filesystem55. This
combines 92 earlier successful cases with a final 66-case run at eight slots;
the final run passed every case on its first attempt with no cleanup errors.
It is not a fresh 158-case run of the final harness. Result/JUnit parity and the
retry reporter were checked against all 158 selected outputs. Evidence is under
`test-results/windows-browser-native`, including `validation.json`,
`qualification-summary.json`, and retained logs/screenshots from the failed
high-load runs. These were local harness tests; Jenkins must run a revision
containing the Windows worker changes before this node can join the browser pool.

Each Windows harness process joins its own kill-on-close Job Object before
starting Chrome. Normal Windows exits first request Chrome's graceful
`Browser.close` through that temporary profile's loopback debugging endpoint.
The job remains the fallback for crashed or unresponsive browsers. A forcibly
terminated runner therefore cannot leave its browser children running. Normal cleanup stops and waits for the job's descendants, even
if the original Chrome launcher has already exited. It signals all children
before waiting, allows up to two minutes for Windows to cancel pending I/O, and
checks exit signals because terminated processes may remain listed in the job.
Windows profiles use short temporary paths to avoid Chromium GPU-cache MAX_PATH issues;
Unix retains workspace profiles to avoid small `/tmp` filesystems. A forced kill
can leave an unlocked temporary profile directory; normal exits remove it.

Local checks (run with the agent's Python):

```text
python -m unittest discover -s tools/jenkins -p test_emscripten_worker_resources.py -v
python -m unittest discover -s tools/jenkins -p test_windows_process_job.py -v
python -m unittest discover -s tools/jenkins -p test_emscripten_automation.py -v
groovy tools/jenkins/test_emscripten_automation_pipeline.groovy
```

The pipeline test exercises both Unix and Windows pools, including preparation
failures, app failures, cancellation, artifact failures during abort, and Windows
`STATUS_CONTROL_C_EXIT`. The process test kills a real runner process and verifies
its owned child exits while an unrelated process remains alive. It also checks
normal cleanup of a locked profile after the original launcher exits and retained
job entries for processes that have already terminated.

# Automation retry visibility

The retry reporter and browser scheduler are loaded once in the initial
`GitHub Status` stage before parallel stages start. Keep dynamic `load` calls
out of parallel work: Jenkins build 89 failed while a JUnit save serialized
the CPS `loadedScripts` map concurrently with a reporter load. The retry
publisher may load the reporter in the final post block if initialization
failed before the parallel stages ran.

The pipeline publishes an **Automation / Automation retries** Plot graph after
all stages, including failed and aborted builds. Complete coverage contributes
three series: **Total**, **Native**, and **Browser**. Native includes Cinebench.
Incomplete coverage contributes only **Incomplete (at least)**, showing observed
retries without treating unstarted or missing tests as clean zeroes. A failed
case that exhausts its attempts is complete; a killed or unstarted case is not.

One retry means one extra whole-case attempt: passing on attempt 3 counts as
2 retries across 1 case. Install/install2/play phases, screenshot recovery inputs,
asset downloads, and checkout retries do not contribute. Passing after a retry
still passes the build; the description makes the retry count visible in history.
For example: `Passed - 3 retries across 3 cases (native 3, browser 0)`.

Each build archives `automation-retries/report.html`, `report.txt`, `report.json`,
and `counts.csv`. The reports list all cases with app, target, worker, attempt and
retry counts, final outcome, and artifact links. Retried cases appear first,
including links to retained logs and failure screenshots. Plot points link to
the HTML report. The plain-text report works without HTML rendering or a markup
formatter change. Reporting errors are logged without replacing the test result.

Native runner invocations now write `run.properties` with their planned cases,
executable, profile and Jenkins `BUILD_TAG`; each case atomically updates
`case.properties` before an attempt and after its terminal outcome. Only records
from the current build are collected, so a setup failure cannot count old files.
Each Windows app architecture expects one invocation; the other native stages
expect two. Both Windows architectures must report before coverage is complete.
Update these counts and the expected source list if the stage layout changes. Browser coverage uses
the scheduler's complete plan, per-attempt Chrome logs, and final `results.json`.
The small aggregate records are kept in Pipeline's serializable state.

The graph uses `automation-retries-history.csv`, separate from Cinebench's
`plot.csv`, and retains trend points when old builds are removed. It uses the
already installed Plot and Pipeline Utility Steps plugins; Windows agents need
no additional software. Jenkins builds and stashes the new runner from source,
so this reporting change does not require a new automation asset ZIP.

History starts with builds using this Jenkinsfile. Older builds are not modified
or backfilled.

Run the reporting regression checks with:

```text
groovy tools/jenkins/test_automation_retry_report.groovy
groovy tools/jenkins/test_emscripten_automation_pipeline.groovy
groovy tools/jenkins/test_publish_pipeline.groovy
java tools/automation/BoxedWineRunner/Build.java tools/automation/BoxedWineRunner automation-runner/bin/BoxedWineRunner.jar --test
```

The report test also supports `-Dboxedwine.test.jenkinsSandbox=true` and
`-Dboxedwine.test.plotPlugin=true` when Jenkins core and the installed
script-security/Plot dependencies are on the Java classpath. This checks the
reporter's Groovy/JDK calls under the default whitelist (mocking only Pipeline
steps) and passes both complete and partial CSVs through the real Plot reader.
It does not start a Jenkins controller or change script approvals.

# Native automation filesystem

The root `Jenkinsfile` downloads the full native automation filesystem separately
from the app archive named in the `Jenkinsfile`. The filesystem URL, size, and SHA-256 are
pinned in [`../automation/BoxedWineRunner/filesystem.properties`](../automation/BoxedWineRunner/filesystem.properties).
The bundle contains no filesystem. Every native worker verifies the direct
download and applies the existing GDI renderer settings to each 2D test's
writable root. OpenGL demos retain the filesystem's original graphics settings.
The downloaded ZIP is unchanged. See the
[runner instructions](../automation/BoxedWineRunner/README.md#native-filesystem) for local use
and the [release checklist](../buildWine/RELEASING.md) for advancing the pin.

The current app archive is `automation105.zip`, served to Jenkins workers at
`http://192.168.48.93/automation/automation105.zip` from `/automation` on that
server. Apache restricts the route to the LAN and disables directory listings.
The browser manifest pins its size and SHA-256. On master, native and browser
automation use the checkout's filesystem 75 pin at
`https://boxedwine.org/v2/75/TinyCore15Wine11.0.zip`. Revision 75 adds
native joystick and gamepad input through winebus. Both archives include the
Game Controllers fixes. The [browser controller probe](../buildWine/probes/joystick.md#browser-builds)
exercises each Emscripten build against the web archive.
The standalone automation105 bundle retains its original revision 73 pin.
Jenkins uses the checkout's filesystem.properties for all workers.
Artifacts and validation for revision 75 are in `tmp/filesystem-v75-release`.

Automation105 uses the existing x86 NVIDIA reference for 3DMark2001's second
image-quality scene on native Metal, Adreno and Asahi. All three ARM64
renderers match it after the x87 rounding correction. The other scenes,
WebGL recordings and pixel comparison rules are unchanged.

Automation104 extends only Tropico's wait for `completed.png` to 600 seconds.
The MT interpreter on the Linux M1 can spend more than five minutes copying
files. The subsequent DirectX and launch dialogs use the default 300 seconds.
On `linux-aarch64`, 3DMark2001 selects `webgl-asahi`. Its four quality images
come from the M1's `IQ01I_LastI.bmp` through `IQ04I_LastI.bmp` outputs, using
the original WebGL recording's rectangles. The native Asahi profile is separate.

Automation101 checks the Pause label in the Steel Soldiers Metal browser
recording, holds P for two seconds to resume and waits for the gameplay HUD
before opening the mission menu.

Automation100 pinned filesystem 64 for standalone runs. All native
MechCommander 2 recordings now use `WHILEWAITING=5,LBUTTON,552,438` while
waiting for the mission HUD and reset it immediately afterward. The Windows
ARM64 Adreno recording already did this and is unchanged. Normal and dropped
Load click tests passed on Windows and Linux. Both scenarios also passed from
the packaged archive on Linux x64 with filesystem 64, with all eight gameplay
checks and no Load clicks after the HUD appeared. The Metal recording was
tested on Linux because the Mac SSH session could not open a native video display.

Automation99 retains automation98's
System Shock 2 Indeo installation and updates Diablo II's overlapping-dialog
comparison as described below. The filesystem also retains revision 61's
DirectMusic DirectSound8 interface fix;
Ski Resort Extreme's music still needs DirectMusic scripting support.
Revision 59's full and web archives are published and verified at `/v2/59/`;
`/v2/latest` still selects revision 59. Release records
are in `tmp/filesystem-v59-release`. Both local and published build site tools
select the web ZIP under `/v2/75/` on master.
Automation98 installs System Shock 2's Indeo codec and checks the dialogs that
the earlier recording skipped. Its clean Windows Win32 and x64 qualification
includes successful codec installation and registration, all existing gameplay
checks through the 3D training scene, and normal shutdown. The installer uses
Windows 98, then switches to XP for gameplay with the existing audio workarounds.
The base installer and all four native profiles are updated; gameplay recordings,
original game files and other apps are unchanged. Browser, Linux x64, macOS and
Windows ARM64 have not been rerun for this change. Windows evidence is retained in
`tmp/system-shock-indeo/qualification.json` and the archive's
`automation/provenance/release98.json`.

The later Linux ARM64 run on `james@192.168.48.193` used hardware Asahi OpenGL
on an Apple M1, filesystem61 and the unchanged `native-asahi` recordings.
With the owned-dialog fix, installation passed, but gameplay stopped with
`InvalidImmediate: ushr v16.4h, v16.4h, 0`. The ARM64 JIT now leaves the destination
unchanged for zero-count MMX/SSE immediate right shifts. Both new regression
cases fail before that fix and pass after it; all 916 ARM64 unit tests pass in
fast mode. A fresh full automation run then passed all three phases with exit
code 111, installed and registered Indeo, matched all eight gameplay checkpoints,
and exited normally in 231 seconds without retries. Host sound was disabled.
Evidence for the initial failure and fixed run is in
`tmp/system-shock-indeo/arm-results/validation.json` and
`tmp/system-shock-indeo/arm-fixed-results/validation.json`. This later qualification
does not change the immutable automation98 archive or its embedded provenance.

Automation99 accepts either order of Diablo II's Video Test and Readme dialogs.
The old full-dialog comparison could time out when Readme covered Video Test;
the new `(184,213,427,37)` region checks the same identifying instructions above
the overlap. Its reference is an exact crop of the original image. The existing
Run Test click lies below the overlap, so no input, timing, threshold or recovery
action changes are needed. All eight installer gates remain, including video-test
success, Readme dismissal and installer exit. The base recording and all four
native profiles use the same change. Original demo files, gameplay recordings,
other reference images, other applications and the bundled filesystem pin are
preserved. `tools/automation/BoxedWineRunner/fix_diablo2_dialog_order.py` rebuilds
the immutable archive from the pinned automation98 source with Python and Pillow;
its sidecar records the ZIP CRC and unchanged-member verification. The earlier
validation is retained under `automation/provenance/automation98-validation.json`.
New evidence is in `automation/provenance/diablo2-dialog-order.json` and locally
under `tmp/simtower-owned-fix/diablo-automation-update-v2`.

Linux x86_64/native-intel qualification on `james@192.168.48.93` passed all ten
fresh installs without retries; the original recording passed seven of ten.
Separate screenshot preconditions established Readme on top in three passing
cases and Video Test on top in one passing case. These diagnostic preconditions
are not part of the packaged recordings. A complete install/play run also
passed on its first attempt with the frozen CI engine and filesystem61
(72s install, 83s gameplay). The ten-repeat and order controls used the pending
Wine unmanaged-stacking fix and engine XQueryTree/ConfigureWindow support.
Both binary pairs therefore have passing coverage. Runtime qualification was
limited to Linux x86_64/native-intel; other native profiles and browser scripts
were checked for the exact transformation, not executed.

Automation97 adds a qualified `webgl-asahi` browser profile for 3DMark03 on
Linux ARM64. Its Wings and Nature references come from the Asahi renderer;
the actions, comparison regions, thresholds and other profiles are unchanged.
See the [26R2 qualification](#release-26r2-asahi-3dmark03-references) for the
successful ST/JIT trials and the separate unresolved startup stall.
It retains automation96's runner, original demo files and bundled filesystem58
pin; Jenkins uses the checkout's newer filesystem pin independently.

Automation95 retains automation94's Steel Soldiers pause/resume recording and
adds two independent 2x2 color gates to Bang! Bang!: cyan sky at (260,65) and
green ground at (260,440), both inside the client area. Its original five
checkpoints, actions, timeouts and game executable are unchanged. Reproduce the
asset update with `tools/automation/BoxedWineRunner/add_bang_color_checks.py`.
Filesystem57 fixes Wine's 32-bit flood-fill comparisons to ignore unused pixel
bits set when presenting a window. This prevents ground color crossing the
black terrain boundary. Both border and surface fills, including custom RGB
masks, are covered by `tools/buildWine/probes/floodfill-color.c` (12 checks).
The old web filesystem fails the new sky gate; both corrected filesystems
pass all seven gates in ST, MT, ST JIT and MT JIT with Jenkins85 runtimes.
Both filesystem variants also pass the native seven-gate recording and all 12
probe checks. Local evidence is retained under `tmp/bang-sky-20261208`; this
does not claim a complete Jenkins suite run.

Automation94 changes only Steel Soldiers' Windows browser (`webgl-default`)
play recording. After the existing base comparison it verifies the Pause label,
holds the second P press for 2000 ms, restores the normal 500 ms press duration,
and verifies that play has resumed before pressing Escape. The paused game's
resume handler polls the current key state, so a short press can fall entirely
between polls even when both buffered key events were delivered. The separate
state comparisons detect a missed transition at its source.
The new pause reference covers a stable 36x10 region through the Pause lettering.
The resumed-state check reuses the original game HUD reference, since pausing
hides the HUD. The existing base comparison continues to check the 3D scene.

The original scene/menu/exit comparisons, comparison threshold, timeouts,
whole-case retry policy, other profiles, and game files are unchanged.
Three fresh, single-attempt Windows/NVIDIA multithreaded runs passed all ten
play checkpoints and exited successfully using CI85's original runtime and
filesystem56. A control omitting the unpause press failed at the new HUD check,
before Escape, as expected. Saved opposite-state, blank and shifted-image
controls also fail with the recorder's unchanged pixel matcher. Six earlier
candidate passes and the final marker refinement are retained with the complete
qualification evidence in `automation/provenance/release94.json`.

Automation93 narrows vkQuake's native Mesa portal comparison from 230x220 to
180x220, excluding the animated torch edge that caused build 80's Linux x64
retry. Its reference is an exact crop of the previous image; the central portal
and separate upper-arch checkpoint remain checked. The input sequence,
comparison threshold, timeouts and game files are unchanged.

The saved failed frame changes from 24 differing pixels to zero with this crop;
the original upper-arch check also passes. Blank and shifted-image controls
still fail. Two fresh single-attempt native Mesa runs on the Linux x64 worker,
using build 80's runtime, passed both checkpoints. All browser overlays are
unchanged. Automation92's Descent 3 recovery is retained; Motorhead and its
existing whole-case retries remain unchanged by the user's decision.
Evidence is under `tmp/catalog-automation/release93-vkquake` and in the archive's
`automation/provenance/release93.json`.

Automation92 updates only Descent 3's native Adreno briefing recording. Build 80's
Windows ARM64 attempt stayed in the briefing after its single Escape press.
The recording now preserves that initial 500 ms Escape and sends 500 ms Space
presses every 60 seconds while waiting for the existing mission HUD screenshot.
Recovery stops after the HUD matches, and the normal 100 ms press duration returns.
All reference images, later world/pause/abort/exit checks, timeouts, game files,
filesystem 55 and browser recordings remain unchanged.

The exact Adreno profile passed two fresh single-attempt runs on the local
Windows x64/NVIDIA PC: the complete candidate and a control omitting the first
Escape so Space recovery had to advance the briefing. Both passed all ten play
checkpoints; no recovery occurred after the HUD. The user accepted this local
qualification as sufficient for Jenkins rollout, with future CI runs assessing
the intermittent timing behavior. This release does not claim an ARM rerun.
Evidence is under `tmp/catalog-automation/release92-descent` and in the archive's
`automation/provenance/release92.json`.

Automation91 changes only the automation copy of Force Commander's `Smush.dll`.
Timer cancellation waits for an active callback, and final timer shutdown joins
the worker before closing its handles or releasing its memory service. The public
download and web demos retain the original DLL. See the
[patch and validation notes](forcecommander-automation-patch.md) for the exact
input/output hashes and reproducible generator.

The patch passed six real Wine thread-lifecycle checks, 42 instruction-level
checks, and 36 complete first-attempt game cases: 17 Linux native, 11 Windows
native, and eight browser cases covering ST, MT, JIT, and MT JIT. The load tests
reached 15 Linux native cases, nine Windows native cases, and six Mac browsers.
All original screenshot gates and timeouts remain in place. Other game files,
runtime code, and coverage are unchanged. This does not establish fixes for
every Force Commander crash or for Motorhead; complete Jenkins qualification
and the three-build first-attempt clean streak remain separate requirements.

Automation90 updates Diablo II's installer recording and Force Commander's
startup input on the native Intel profile. For Diablo II, the recorder clicks
the ReadMe dialog's title bar while waiting for its original screenshot.
Build 75 had reached that dialog but its inactive title bar prevented the active
dialog image from matching. The installer itself was still waiting normally.

The recording passed two fresh solo JIT cases and six simultaneous browser
cases covering ST, JIT, MT and MT JIT. Two additional diagnostics deliberately
gave focus to another guest window, confirmed the inactive title bar, then
recovered and matched the full original dialog image. Those two diagnostics
were interrupted after their sessions remained open past the final installer
screenshot; they are focus-recovery evidence, not full case passes.
The eight complete candidate cases used one attempt each.

Force Commander uses Space to skip the opening movies while awaiting the first
main-menu screenshot. Escape could arrive late and open Exit confirmation.
The new input passed eight complete cases plus three complete controls that
deliberately pressed Space after the menu appeared, on Win32 and Win64.
These checks do not establish a fix for the intermittent audio-thread crashes.

Only the two input recordings changed; game files, screenshot references, timeouts,
runtime code and coverage remain unchanged. The diagnostic helper is not in
the archive. Evidence is under `tmp/catalog-automation/release90-final`.
Force Commander remains enabled; full Jenkins qualification is still required.

Automation89 updates the Windows ARM vkQuake recording to enter
`map start;wait;pause` through the game's built-in console before the existing
screenshot-and-quit sequence. This is the same input sequence already used by
the Intel profile. Build 73 rendered the expected scene but failed the portal
screenshot on 26 pixels near a flame; the old ARM recording restarted the map
without pausing its animation.

The new ARM recording passed two fresh solo cases and five simultaneous cases,
each on its first attempt with both original screenshot gates and normal exit.
Only that profile's input recording changed. Game and configuration files,
reference images, timeouts, runtime code, and coverage remain unchanged.
Evidence is under `tmp/catalog-automation/release89-draft`. Full Jenkins
qualification remains required; Vantage remains excluded.

Automation88 updates Deadlock's final installer recovery. It retains the click
that closes the shortcuts folder and also clicks Finish when Setup Complete is
still open. Build 71 left Setup Complete open while recovery only clicked the
folder-close position. A Finish-only candidate left the folder open, confirming
that both actions are needed.

The recording passed seven fresh Windows ARM install-and-play cases, including
five simultaneous cases, plus two diagnostic cases with the initial Finish
click deliberately omitted. Every case completed all original screenshot gates
and exited normally on its first attempt. Only the final recovery command
changed; game files, reference images, timeouts, runtime code, and coverage are
unchanged. Evidence is under `tmp/catalog-automation/release88-draft`. Full
Jenkins qualification remains required, and Vantage remains excluded.

Automation87 corrects Tropico's intro input sequence. It confirms each of the
eight intro pages before clicking Next once, preventing repeated Next input
from carrying into another main-menu option. The recording passed 21 fresh
browser cases across all four modes, including 15 simultaneous Linux ST cases,
and two fresh native Mac cases. Every case passed its first attempt with all
original gameplay and exit checkpoints and the original timeouts.

Only Tropico's play recording and seven additional intro-page references
changed. All game files, existing reference images, coverage, and runtime code
are unchanged. Force Commander and Motorhead remain enabled; their intermittent
crashes are still under investigation. Full Jenkins qualification remains
required. Release evidence is under `tmp/catalog-automation/release87-draft`;
Vantage remains excluded.

Automation86 extends Pharaoh's two simulation checkpoints (occupied house and
settlement) to ten minutes each and gives its browser phases a twenty-minute
budget. Other checkpoints retain their five-minute limit. These are maximum
waits: a matching screenshot continues immediately. Two unchanged solo ARM ST
runs reproduced build 67's failure at the old five-minute house limit; the
same checkpoint matched after more than six minutes with a longer diagnostic
wait. Three fresh simultaneous ARM ST installs and playbacks then passed every
original checkpoint on their first attempts. Game files, input commands,
reference images, comparison thresholds, and coverage are unchanged.

The archive also includes the current native runner already used by Jenkins,
with the qualified LAN filesystem downloader. Its class payloads match the
previously qualified runner exactly. The archive CRC, every retained member,
all 51 prepared overlays, cache reuse, five host profile selections, and Linux
Info-ZIP/Windows tar extraction passed verification. Release evidence is under
`tmp/catalog-automation/release86-draft`; full combined CI qualification follows
publication. Vantage remains excluded.

Background checks launched from Windows must use Windows OpenSSH (`ssh.exe`
and `scp.exe`), with `subprocess.CREATE_NO_WINDOW` for Python subprocesses.
Repeated WSL startup can let WSLg steal desktop focus. Do not start WSL for
polling or transfers, or change WSLg settings to work around polling.

Browser app automation pins the native app bundle in `emscripten-automation.json`
and uses the same full Wine filesystem pin as native automation. The full root
includes Gecko and file associations needed by recorded installer flows (for
example Caesar III's browser bookmarks page). The browser preparer repackages
each app's files, recordings and captures into an overlay and applies the native
runner's GDI registry settings for 2D apps. App executables, recordings, and screenshot
references are copied byte-for-byte from the archive, including the installer
fixes described below. Native and browser automation use the same packaged files.

The browser manifest lists eligible demos under `apps` and explicitly excludes
native-only games under `native_only_apps`. Preparation verifies that their union
matches the shared archive exactly, then creates overlays only for `apps`.
Missing, unclassified or overlapping entries fail preparation. Alice and Alone
in the Dark are native-only; the browser runner never launches them.

The requested 3DMark browser scope is 2001 SE, 03 and 05. All three are
included in automation93: 2001 SE and 05 use all four targets; 03 uses ST and
ST JIT because its original FMOD worker lifetime race blocks MT and MT JIT.
3DMark06 is native-only. Vantage was removed from automation81 and from the
manifest's archive inventory at the user's request on December 4. The retained
Vantage diagnostics below are historical and are not release blockers.

Automation93 covers 57 functional native apps plus the separate Cinebench suite.
Browser coverage remains 51 apps with 202 enabled target cases. New browser demos use the
normal parallel-per-demo scheduling policy. Existing per-app worker restrictions
remain in force. Automation85 adds bounded Steel Soldiers dialog recovery and
a captured Mac 3DMark03 renderer profile; it preserves the original game files
and screenshot gates. Packaged full/web filesystem probes passed 700 pixel
checks across all browser workers and both Windows runtimes, and fresh Steel
Soldiers runs passed against both archives. These focused checks do not replace
full Jenkins qualification. Existing game startup and installer flakes remain
recorded; no new test exclusions or whole-case retries were added.

The shared archive is larger than 4 GiB and requires ZIP64 support. Jenkins uses
Info-ZIP with ZIP64 support on Linux/Mac and Windows' bsdtar; the Windows wget
builds support large files. Local extraction checks read an archive member beyond
the 4 GiB offset with both bsdtar and Info-ZIP.

Browser apps default to all four targets. An app can specify a nonempty, unique
`targets` list under `app_settings`, such as `["st", "jit"]`, when a documented
compatibility limitation excludes other modes. Jenkins queues only those
combinations. Each case keeps its install, play and retry phases on one worker;
different modes of a demo may use different compatible workers. Invalid,
duplicate or empty target lists fail.
The command-line runner follows the same selection for batch runs and records
excluded combinations in `inputs.json`; they are not successful JUnit cases.
An explicitly requested disabled `--app`/`--target` combination fails before
preparing assets or launching a browser. Asset preparation itself remains shared
by all targets.

An optional `wine_debug` string under an app's settings sets guest `WINEDEBUG`
for every phase through the existing `-env` launch option. The value is recorded
in `launches.json`; changing it invalidates the prepared cache. SimCity enables
`fixme-all,+timestamp,+seh,+loaddll` to capture its intermittent shutdown
exception, which occurred after all eight checkpoints in Jenkins 69. Two fresh
unchanged solo MT runs and 45 concurrent traced MT runs passed on the Linux x64
worker. Those passes do not establish a fix; tracing can affect timing.

The `graphics=opengl` setting selects the test's graphics backend, not the
original game's API. Direct3D games such as Thief use WineD3D's WebGL path in
the browser and remain eligible for all four targets. Games that require native
OpenGL are kept in the native suite.

New recordings use `VERSION=3`, which corrects screenshot source-row clipping
for windows extending above the desktop. Version 2 playback preserves its
historical pixels for existing references. `automation48.zip` requires a runtime
with version 3 support; keep older recordings at version 2 unless their images
are recorded again with the new recorder.

Daytona's final installer recovery cycles both the Read Me close button and the
installer Exit button. The original single Exit click can be consumed by a late
window; its recording otherwise retries only Read Me. This change uses the
existing `WHILEWAITING` command and preserves every screenshot assertion.
Firefight checks the final dialog's caption and completion message using an
exact crop of its original reference. This excludes the buttons' unstable
keyboard-focus outlines and the unrelated desktop background. It then retries
its recorded No button along with Read Me close, so a missed final click cannot
leave the completed installer open. Its gameplay references remain unchanged.
RCT2's installer can also be hidden behind Explorer. `automation39.zip` adds
`WHILEWAITING=5,LBUTTON,624,11` before its fifth installer screenshot, closing
that obstruction while retaining the original screenshot and subsequent steps.
The archive also includes the runner that preserves every native attempt.
`automation40.zip` retains these changes and retries AbiWord's final No click
if its Save changes dialog appears late; no application or reference image changes.
`automation41.zip` also restores Firefight's final dialog focus and shortens
F16's two back-menu presses. It requires the recorder's `PRESSDURATION` command.
The bundled runner recognizes native success markers in its diagnostic metadata.
Application files and reference images remain unchanged.
`automation42.zip` adds RealDeal's completion-text check with Explorer recovery
and brings Deadlock's completed-installation message forward before its first
assertion. RealDeal has one new screenshot crop; existing reference images and
all demo files are preserved.
`automation43.zip` adds Deadlock's Information-dialog OK recovery while waiting
for Finish. It preserves the demos, reference images and runner byte-for-byte.

# Browser app automation

`run_emscripten_automation.py` runs the 46 eligible app tests in the pinned
automation archive across the four recorder-enabled browser targets: ST, MT,
ST JIT and MT JIT. This includes
each app's `Install.txt`, `Install2.txt` and `Play.txt` phases in order, with the
original working directories, program arguments, resolution, bit depth, CPU
affinity and environment overrides. Like the browser launcher's GDI preset, it
sets `WINE_D3D_CONFIG=webgl=0,webgl_glsl_es=0` so Wine allows the
native suite's paletted display modes. Movies selects the WebGL profile instead,
uses a hidden SDL window, and runs playback from its unchanged installed overlay.
It downloads and verifies the bundle and
full Wine ZIP using the pinned size and SHA-256 before preparing local overlays.

Each app attempt gets a fresh headless Chrome profile under its output directory
and one tab. Profiles use the workspace filesystem and are removed after each
attempt; they do not use the host's potentially memory-backed `/tmp`. Its phases
navigate that same tab and share one local origin and IndexedDB filesystem,
flushed before the next phase. Playback
waits for guest processes to finish after `DONE`, allowing Wine and installers
to finish writing files and registry data. Success requires exit code 111, a
successful filesystem flush and no uncaught browser errors. A premature browser
exit or timeout fails. Failed apps retry from installation with a new profile;
other apps and targets still run. No existing desktop Chrome process is killed.

The four app automation targets use `-sEXIT_RUNTIME=1` so `Module.onExit` can
flush IndexedDB and report the result. Leave `--emrun` off these targets.
Emscripten 7.0.5 activates its browser exit hook on `127.0.0.1` and can close
the tab before the flush completes. The client sends failure screenshots
through `Module.boxedwineAutomationFileDump` and waits for uploads before
reporting the result.

Build and run locally from WSL with the pinned emsdk activated:

```sh
cd project/emscripten
make automation
make automationMultiThreaded
make automationJit
make automationMultiThreadedJit
cd ../..
python3 tools/jenkins/run_emscripten_automation.py --prepare-only
python3 tools/jenkins/run_emscripten_automation.py --prepared \
  --output tmp/browser-automation-run --chrome /path/to/chrome
```

The output directory must be new. Omit `--prepared` to download/prepare and run
in one command. `--prepared` verifies the prepared files before reusing them.
`--reuse-prepared` verifies and reuses a worker's cache, preparing it when missing,
out of date, or corrupt. Both modes verify the pins and prepared file hashes.
Use repeatable `--target st|mt|jit|mtjit` and `--app NAME` to select a subset.
The app names are listed in `emscripten-automation.json`; names such as `opentdd`
and `rtc2` retain the native bundle's spelling. `--retries` defaults to three
and `--timeout` to 900 seconds per phase.

## Investigating retries

A green build can contain failed attempts. Inspect every `attempt-N` directory,
not only the final result. Jenkins permits three total attempts per native or
browser demo case, so intermittent failures remain distinguishable from cases
that fail every attempt. A successful retry does not count toward a consecutive
first-attempt clean-build streak. Browser artifacts retain console output, phase status,
the failed screenshot crop, pixel diff and full desktop. Native runs retain the
same diagnostics plus the actual command arguments under
`automation-results/run-*/APP/attempt-N/PHASE/`; a new runner invocation gets a
separate directory. Jenkins archives these even if a later attempt succeeds.
The input manifest records archive/runtime hashes. Keep failures from distinct
phases and causes separate when comparing repeats.

The November 2026 investigation of app-automation builds 1 and 2 identified:

* **RCT2 installer obstruction:** Explorer can cover the next installer dialog.
  The archive recording change above closes it. Twelve fresh Linux x64 browser
  cases (three per target), plus two Win32 and two Win64 native cases, passed
  without retries before publication. Eight further Mac browser cases (two per
  target) also passed on their first attempts.
* **AbiWord exit dialog:** the final No click could precede the Save changes
  dialog, leaving the application open after all screenshot checks passed.
  `automation40.zip` adds a recovery click at `(515,417)` while waiting for exit.
  All existing screenshot checks and original application files are preserved.
  The exact recording passed four Win32 and six Win64 fresh runs, including
  Win64 runs that exercised recovery, and 24 browser runs (all four targets
  twice on each of Linux x64, Linux ARM64 and Mac).
* **Signal suspension:** `sigsuspend` corrupted the restored mask, could return
  success instead of EINTR, and could lose a signal between checking pending
  delivery and registering its wait. This matches wineserver shutdown stalls
  reproduced in BassTour and Caesar III. Restoration now belongs to each signal
  frame, including nested handlers, and both thread and process signals wake
  the suspended receiver. See the independent Linux probes in
  [`../testing/cpu/README.md`](../testing/cpu/README.md#signal-suspension).
  Wakeup conditions are retained while holding the process thread-list lock,
  then signaled after releasing it. Copying them in `iterateThreads` callbacks
  was too late: those callbacks run after the lookup lock is released, allowing
  an exiting thread to be deleted first. The native regression forces removal
  during the snapshot and checks that waiting on a condition does not retain
  the thread-list lock.
* **Forced shutdown:** a guest thread leaves the process list before its final
  memory cleanup. Freeing shared decoder pools at that point raced with
  `KProcess::cleanupProcess` / `DecodedOpCache::removeAll`, producing the secondary
  Wasm out-of-bounds error after an automation timeout. Shutdown now waits for
  complete thread cleanup before destroying shared pools. The original timeout
  remains a failure; the fix does not convert it into a passing attempt.
  Twenty-four deliberately shortened MT/MTJIT timeouts and four production
  five-minute browser timeouts exited cleanly. Native timeout exit also stops
  guest threads before running static destructors.
  A subsequent windowed probe exposed a shutdown deadlock: the UI waited for
  the final guest thread while that thread waited for cursor cleanup on the UI.
  Thread-termination waits now service queued host callbacks on the UI thread,
  without consuming input or quit events. The Win32 and Win64 reproductions
  both changed from a seven-minute outer timeout to the intended recorder
  exit code 2 after five minutes.
  Build 9 exposed a separate Mac timeout crash after guest cleanup: the global
  OpenGL backend was destroyed after its static mutexes. Both archived crashes
  symbolize to `KOpenGLSdl::~KOpenGLSdl` during `exit` (binary UUID
  `3F3A8067-7520-30E7-A51B-8A0C8ED8AB51`). The timeout path now calls
  `KNativeSystem::shutdown()` before exiting, matching normal shutdown order.
  In Jenkins's Mac desktop account, the independent windowed timeout probe
  reproduced SIGABRT with the old runtime after 307 seconds. Two corrected
  runtime runs returned the intended code 2 after 312 seconds, without an
  outer kill. Win32 and Win64 also returned code 2 after 309 and 332 seconds
  with video enabled through SDL's dummy driver. This fixes the host cleanup
  failure, not F16's guest mixer fault.
* **Early screenshot overflow:** before the first guest frame, SDL's host
  renderer can still have different dimensions from the requested guest mode.
  A captured Win64 stack showed `SDL_RenderReadPixels` copying 928x1080 pixels
  into a 1024x768 guest buffer. Readback now waits for matching dimensions;
  failed readbacks cannot publish an uninitialized capture, and crops outside
  the current guest frame are rejected. This is separate from F16's guest fault.
* **Recovery clicks:** `WHILEWAITING` delivered button coordinates without moving
  the recorder's cursor after a guest warp. Wine could briefly report the click
  position, then revert to the stale position during polling. Recovery now moves
  the cursor and updates the held-button state. This was investigated after an
  ARM Caesar III replay remained on its start menu despite repeated clicks.
* **Recorded click coordinates:** Cinebench's recording moves directly from its
  license button to the CPU Run button without a `MOVETO`. Button messages used
  the new coordinates while cursor polling still returned the license button's
  position, cancelling the click. Recorded button events now move the cursor
  too. A probe without `MOVETO` failed on Win32, Win64 and all four old browser
  targets, then passed on all six corrected targets. The unchanged Cinebench
  recording passed on Win32 and Win64, including its numeric score output.
* **Input duration:** a slow game frame can drain a 100 ms press and release
  together, leaving no pressed state for its frame update. Releases now use the
  same one-second spacing as other recorded input. Modifier metadata is applied
  with its corresponding event, rather than advertising the release early.
  This also addresses a native Daytona replay that remained on the title screen
  after Enter. The independent slow-frame keyboard check failed on all four old
  browser targets and passed on all four updated targets. Twelve fresh native
  Win32 Daytona installation/playback runs then passed without retries.

`PRESSDURATION=milliseconds` changes how long recorded keys, recorded mouse
buttons and recovery input remain pressed. The default is 1000 ms; accepted
values are 1 through 10000. Use a shorter duration for menus that repeat a held
button, and restore the default afterward if later frames need a longer press.
The command changes input timing only; screenshot checks and timeouts remain
unchanged. Native Win32/Win64 probes measured both 100 ms and 1000 ms presses
and rejected zero, out-of-range and nonnumeric values with exit code 99.
Recorded mouse, recovery mouse and keyboard checks at 100 ms also passed on
all four browser targets.

`TIMEOUT=seconds` changes the deadline for subsequent playback commands. The
default is 300 seconds; accepted values are 1 through 3600. Use it for a measured
slow loading checkpoint, then restore `TIMEOUT=300` afterward. It does not skip
screenshots or change the success exit code. The outer Jenkins/browser timeout
must also allow the complete phase to finish. Native probes checked a one-second
deadline and rejected zero, negative, excessive, empty and malformed values with
exit code 99.

The F16 recording uses 100 ms presses only for the two back-menu transitions
after flight, then restores 1000 ms. Jenkins build 3's Linux x64 and Mac
screenshots showed the held button skipping the expected Quick Mission menu
and reaching the main menu. The shorter recording passed four fresh Win32 and
four Win64 cases. All four browser targets passed; one of eight browser cases
hit the separate mixer fault below, and the next MT JIT case passed.

`../testing/wine/automationInputProbe.c` provides a small independent recovery
input check. Build with `i686-w64-mingw32-gcc -O2 automationInputProbe.c -o
automationInputProbe.exe -luser32 -lgdi32`, place it in the guest's `/files/`, and run it
with a recording containing `VERSION=2`, `WHILEWAITING=1,LBUTTON,100,100`, and
`DONE` on separate lines. Check `/files/input-result.txt`, not just the recorder
exit code. The probe warps to another position, then verifies that recovery
clicks are visible to polling and that the cursor does not revert afterward.
The old recorder failed this check on all four browser targets; the correction
passed all four with the same probe and Wine filesystem.
For slow-frame checks, pass `--slow-frames`; add `--keyboard` to check Enter
instead of the left mouse button. Synchronize input with the probe's painted
window first: `SCREENSHOT=10,10,1,1,ready.bmp`, where `ready.bmp` is one pixel of
RGB `(13,61,107)`. This prevents startup time from consuming the input before
the window exists. Test recorded `KEYDOWN=40`/`KEYUP=40`, recorded mouse input,
and recovery clicks separately. All three checks passed on native Win32/Win64
and all four browser targets.
Omit `MOVETO` before the recorded mouse button pair to check cursor synchronization
as well. Without `--slow-frames`, the probe's `hold=` result measures its first
observed press duration; test shorter presses separately from the slow-frame
case, whose 300 ms frame intentionally cannot observe a 100 ms press.

For the shutdown regression, pass `--wait-for-timeout`, use the ready screenshot
above followed by `DONE`, and keep video enabled. A hidden test can use host
environment `SDL_VIDEODRIVER=dummy` and `SDL_RENDER_DRIVER=software` instead of
`-novideo`. The probe keeps its window alive for ten minutes; the recorder must
capture its failure artifacts and exit with code 2 at its five-minute timeout,
without requiring an outer process kill.

### RealDeal installer Finish recovery

Build 14's ARM Linux MT case failed all three installer attempts after matching
every screenshot, including the completion message. The Finish dialog remained
open at `DONE`. The recording clicked Finish once, then its exit recovery only
clicked Explorer's close position `(625,12)`. A lost Finish click therefore left
setup open until the recorder returned exit 2. Gameplay was never reached.
Build 13 passed on the same worker with identical RealDeal files, runtime,
harness and Wine filesystem; automation49 had changed only SWGB's reference.

`automation50.zip` changes one command: the final recovery cycles Explorer
close `(625,12)`, the setup title `(500,205)` and Finish `(624,548)`, five seconds
between clicks. This brings setup forward and retries Finish while preserving
every screenshot assertion, original input, demo file and reference image.
`DONE` still requires the guest processes to exit successfully.

A controlled Win64 run omitting the original Finish click reproduced all three
Jenkins failure screenshots pixel-for-pixel and timed out with the old recovery.
The corrected recording passed normal and deliberately missed-Finish cases on
Win32, Win64 and all four browser targets locally, plus both cases on all four
browser targets on the ARM worker using the exact build-14 runtimes: 20 complete
cases, 40 phases, no retries. Every forced case logged both focus and Finish
recovery before successful installation and gameplay. The injected omission is
excluded from the archive. Inputs, results and the control are recorded in
`automation/provenance/realdeal50.json`.

The exact timing that consumed the original Jenkins Finish click was not traced.
This correction addresses the demonstrated missing recovery, without changes to
Boxedwine, Wine or the demo. RealDeal MT was build 14's only failed browser case;
the other 83 passed first attempt, and all 132 native runs eventually passed.

### F16 audio mixer race

Automation66 disables the Wine audio device only for F16's isolated automation
root, avoiding this mixer path. The original game and screenshots are unchanged,
and the scheduling defect remains unresolved. See the [release notes](#retry-corrections-and-gpu-references-automation66)
for the reduced audio coverage and qualification evidence.

The original F16 demo executable has SHA-256
`a64e184baa19ad1b1bffb9076c665ad52f6c76c2351bdcd787d6387f84beaad5`.
The reproduced fault is a NULL read at guest EIP `0x00567e06`
(`mov bl,[eax+ecx]`, with both registers zero) in its audio mixer. The mixer reads
the sample pointer at `0x00566762`; the reset routine at `0x005671ed` clears the
region containing that pointer, position and step, then rebuilds it. Its wrapper
at `0x00567d70` sets a disable flag around the reset, but the timer callback checks
that flag only on entry. A callback already inside the mixer can therefore read
the temporarily cleared state. The timer is periodic with flags 1, without
`TIME_KILL_SYNCHRONOUS`. That flag was introduced in Windows XP, as documented
in [Microsoft's DirectShow helper](https://github.com/microsoft/Windows-classic-samples/blob/main/Samples/Win7Samples/multimedia/directshow/baseclasses/wxutil.cpp#L669-L720);
its absence alone is not evidence that a Windows 95 application is incorrect.

The same fault was reproduced with the unmodified executable on native Win64
and ARM browser MT, including a native run pinned to one CPU. This is distinct
from the secondary Wasm shutdown error. The demo README specifies Windows 95;
do not infer failure on that original OS from these Wine/Boxedwine results.
The Windows 95 profile initially appeared to help, but tracing showed that it
hid the fault: Boxedwine's old `SIDT` returned base zero, and Wine's Win9x
instruction handler interpreted the NULL reads as reads of its emulated IDT.
It returned `EXCEPTION_CONTINUE_EXECUTION` at both `0x00567e06` and `0x00567e09`.
The synthetic IDT now lives at `0xffff0000`, outside user address space, so this
compatibility handler cannot swallow unrelated NULL faults. This follows the
[Wine handler's intended kernel-address behavior](https://www.winehq.org/pipermail/wine-devel/2001-October/002221.html).

`../testing/wine/win9xNullReadProbe.c` reproduces this independently of F16.
Build it with `i686-w64-mingw32-gcc -O2 win9xNullReadProbe.c -o probe.exe`, run
`probe.exe` with an application-specific Wine `Version=win95` setting and a
`VERSION=2` / `DONE` recording, and read `/files/idt-result.txt`. It loads Wine's
Win16 kernel, then checks that an application handler receives a NULL-read
exception. The old engine incorrectly reports zero faults; the corrected
Win32 and Win64 engines report one. The same before/after check failed/passed
respectively on all four browser targets with the same Wine filesystem.

Neither a demo binary patch nor a generic change that serializes application
timer callbacks has been applied. Keep the original executable and record any
recurrence with `WINEDEBUG=+seh`, the phase log and failed desktop. The original
Windows 95 scheduler has not been reproduced here; a version-profile setting
is not equivalent to testing that OS.

Scheduling is a remaining compatibility limitation: Wine 11 requests
`THREAD_PRIORITY_TIME_CRITICAL` for its multimedia timer thread and maps Windows
priorities to Linux niceness, but Boxedwine currently ignores `setpriority`.
Pinning guest threads to one host CPU does not reproduce Windows 95's priority
scheduler. The mixer race is reproduced in this environment; whether faithful
original-OS scheduling prevents it remains unverified.

Jenkins build 4 reproduced the same `0x567e06` NULL read on the ARM64 MT browser
target after the menu/input corrections. The recorder timed out and returned
exit 2 with the filesystem flushed, allowing a clean retry. It remains a
separate compatibility issue, not an assertion that the original demo was
defective on Windows 95.

Build 7 reproduced the same NULL read at `0x00567e06` in Win64 playback after
matching the first six screenshots. The archived phase log and failed desktop
show Wine's debugger; the recorder returned exit 2 after 461.72 seconds, and a
fresh install/play retry passed. Passing browser and other native F16 cases
in the same build do not establish a fix for this intermittent mixer fault.

Build 9 reproduced it twice on native Mac and once on ARM64 browser MT. All
three attempts reached the recorder timeout; clean retries eventually passed.
The Mac attempts additionally exposed the OpenGL destruction-order crash
described above. The browser attempt returned code 2 with its filesystem
flushed. Neither the recording recovery nor the host cleanup fix addresses
this audio scheduling issue.

Build 13 again reproduced the same `0x00567e06` NULL read on native Win64
after the first six screenshot matches. The recorder returned exit 2 after
466 seconds, and a fresh install/play retry passed. All four ARM Linux browser
F16 cases passed on their first attempt in that build. The mixer issue remains
unresolved; the SWGB recording correction in automation49 does not affect it.

The independent `../testing/wine/timerPriorityProbe.c` measures normal-priority
work during twelve busy 20 ms multimedia callbacks. Windows reported callback
priority 15 with zero overlapping samples; Boxedwine/Wine reported the same
priority but overlapped in all twelve samples on both Win32 and Win64. A direct
host process affinity restriction and the corrected recorder runtime below
produced the same result. This establishes a scheduling difference without
modifying or running a demo directly on Windows. It does not by itself prove
that scheduling accounts for every F16 failure. Microsoft's archived
[KB148404](https://ftp.zx.net.nz/pub/archive/ftp.microsoft.com/MISC/KB/en-us/148/404.HTM)
describes priority-based timer scheduling on Windows 95/NT, distinct from the
interrupt-context callbacks in Windows 3.1.

### Windows CPU affinity

The Windows `-cpuAffinity` implementation used the borrowed native thread handle
after `std::thread::detach` had closed it. Its unchecked API call failed with
`ERROR_INVALID_HANDLE`, invalidating earlier Windows single-CPU comparisons.
Initial affinity is now applied before detaching; later changes by the running
guest thread use `GetCurrentThread`. Masks select only CPUs allowed by the host
process, clamp oversized counts, and restore the full allowed mask for system
processes. API failures are reported instead of logged as successful settings.
The regression failed before the correction and passes on Win32/Win64 with both
the normal host mask and a restricted mask that excludes CPU 0. The startup-gate
test also passes. Caesar III is the only packaged app using this option; two
fresh install/play runs on each of Win32 and Win64 passed with the corrected
runtime and the unchanged automation41 recordings.

A second startup case selects the new guest thread in TLS before creating its
host thread. Treating that TLS selection as host-thread identity applied the
initial mask to the launcher instead of the new guest. The Windows helper now
prefers the published native handle while startup owns it, then uses the current
host thread after detach clears that handle. The regression recreates this
startup ordering and checks both the guest mask and the unchanged launcher mask;
it failed before the fix and passes on Win32, x64 and physical Windows ARM64.
All 902 native x64 unit tests passed. Fresh Caesar III installation/playback
passed first attempt on Win32 and x64 with the host restricted to CPU 1, using
the original automation55 inputs and filesystem48. This fixes affinity setup;
it does not implement the priority scheduling still missing for F16.

### Other native observations

Jenkins 55 retried Caesar III on Win32 after its city screen and open File menu
had matched. The next checkpoint expected the highlighted Exit game item, but
the retained frame shows the menu with no highlighted item. Playback has only
mouse moves between those checkpoints and no recovery input for that hover.
The recorder exited with code 2; a fresh second attempt passed. The failed
command, recording and three diagnostic bitmaps are retained under
`tmp/catalog-automation/qualification74/ci55-caesar3-win32-attempt1`.
This identifies the failed interaction, not why the menu did not highlight;
the later pass does not establish a fix.

One old Win64 F16 installer process exited with host status `0xc0000409`, before
the game started. Twelve further installer runs under a host debugger did not
reproduce that crash: eleven passed and one reached an ordinary recorder
timeout. No host exception stack was captured for the original crash, so it
must not be attributed to the demo's mixer or claimed fixed by the separate
shutdown correction. Retain a host dump if it recurs. The local suites using
automation39 both completed all 16 demos; Win32 needed no retry, while Win64's
only retry was the AbiWord dialog described above.

The subsequent automation40 suites also completed all 16 demos. Win32 retried
Firefight because its completed-installation dialog had an inactive title bar
instead of the recorded active title bar. The screenshot body matched; recovery
clicks on Explorer did not consistently restore dialog focus. Win64 retried
Real Deal twice before passing: its installer reported `0x80040154`, with Wine
logging that InstallShield class `{91814ec0-b5f0-11d2-80b9-00104b1f6cea}` was not
registered. Firefight's revised recovery alternates the Explorer close click
with a harmless click inside the final dialog to restore focus. Ten fresh native
installs (five per architecture, including deliberate focus loss) and eight
browser installation/playback cases (two per target) passed with the original
reference images. Nine fresh Real Deal installs across three runtime revisions
passed with COM tracing enabled; the intermittent registration failure has not
been reproduced under that tracing and remains unresolved.

Twelve further untraced Real Deal Win64 installs did not reproduce the COM
registration error, but three timed out at the completed installer's Finish
dialog. The old final screenshot checks a mostly blank strip, allowing a Finish
click before completion. A completion-text assertion also exposed the shortcut
Explorer window covering that text on Win32 and single-threaded browser targets.
The revised recording retains the original checks and clicks, closes Explorer
while waiting for the new completion-text crop, and only then clicks Finish.
Automation42 contains this correction. Four fresh install/play runs per native
architecture and two per browser target passed without retries. An additional
deliberately delayed run on each native architecture also passed, exercising
Explorer recovery before matching the completion assertion. Demos and existing
reference images are unchanged; the completion-text crop is a new reference.
This recording correction does not establish a fix for the separate COM error.

Deadlock's installer also opens a program-group Explorer window over its
completion message. Jenkins build 4's Mac ST target timed out twice at the first
`screenshot3.bmp` check, which preceded its existing Explorer-close recovery.
The revised recording brings the message forward with a click on its visible
right edge while waiting for that first check. Its existing Explorer-close
steps run after the message is visible; all assertions and reference images
are retained. The automation42 recording passed two fresh install/play runs on
each of Win32 and Win64 and two on each of the four Mac browser targets, with
no retries.

Build 7's ARM MT JIT installer reached both message assertions, but the later
Finish assertion timed out after 468.44 seconds. Its failed desktop still shows
the Information dialog's OK button at `(513,440)`: the single recorded click
had not dismissed it, and recovery only tried to close Explorer. The reason
that initial click was missed has not been traced. The revised recording
alternates Explorer-close and Information-OK recovery while waiting for the
existing Finish assertion; it retains every assertion, reference image and
original click. Deliberately directing the initial OK click to an empty area
in test-only recordings verifies that recovery is exercised rather than just
relying on another successful initial click.
Automation43 passed three fresh install/play runs on each of
Win32 and Win64, including one missed-click case per architecture, plus two
four-target rounds on Mac (normal and deliberately missed click): all 14 cases
passed without retries. Each forced case logged the OK recovery before matching
Finish. The test-only fault injection is excluded from the archive;
all demo files, reference images and the bundled runner remain unchanged.

Automation44 adds two playback recoveries.
F22 repeats its final Exit click every ten seconds while waiting for actual
shutdown, after all eight existing screenshot checks. Build 9's Windows ARM64
failure remained at that menu after the single recorded click. Daytona repeats
Enter every ten seconds only while waiting for the existing Mode Select image;
the recovery clears when that image matches. Build 9's Linux MT failure matched
the title image but later showed the SEGA introduction while waiting for Mode
Select. Neither failure has an input trace establishing why the initial input
did not complete the transition.
Each recording passed three full install/play runs on Win32 and three
on Win64, plus two rounds across all four browser targets on Windows: 28 cases
total, without app retries. One native run per architecture and one browser
round per demo deliberately omitted or redirected the initial input; every
forced case logged recovery and then passed the unchanged checks and real-exit
requirement. An earlier normal Daytona browser round also passed its app phases
but exposed the Windows profile-cleanup race below; the complete eight-case
round was rerun after that correction. The archive excludes fault injection,
preserves all demo files, reference images and the bundled runner byte-for-byte,
and retains the previous validation manifest as provenance.

The final automation41 suites with the input/capture/shutdown corrections passed
all 16 apps on Win32 and all 16 on Win64 without retries. These runs preceded the
additional Windows affinity correction above.

The archived Mac F16 attempt also reported its recorder timeout but did not
exit until the runner killed it at 30 minutes. Its menu failure matches the
Linux screenshot, but the subsequent shutdown hang has no captured host stack.
The corrected runtime builds on Mac; testing from the separate SSH account
stops before Wine starts because that account has no display. Validate the
shutdown in the actual desktop account rather than treating an SSH launch
failure as an application result. The build 9 investigation above subsequently
ran the independent timeout probe in Jenkins's Mac account and validated the
OpenGL cleanup fix there. The original 30-minute hang still has no captured
stack establishing that it had the same cause.

Jenkins build 4 subsequently completed all native application phases and
Cinebench on Win32, Win64, Windows ARM64, Linux x64, Linux ARM64 and Mac ARM64
without retries, including F16. A passing Mac run does not directly exercise
its earlier timeout path.

Build 4 also passed all 64 browser cases: 32 on Linux x64, 12 on Linux ARM64,
and 20 on Mac ARM64. All four targets overlapped within each of the 16 demo
groups, with one demo group per worker at a time. Deadlock/Mac ST needed three
attempts for the obstruction fixed in automation42; F16/ARM64 MT needed two
after the mixer fault above. The other 62 cases passed on their first attempt.
This build used automation41 and preceded the additional Windows affinity fix;
automation42's local qualification is described above.

Build 5, using automation42 and the Windows affinity correction, passed all
102 native app/benchmark runs (180 phases) without retries. All 64 browser cases
also passed, with 63 passing on their first attempt; Firefight MT JIT passed on
its second attempt after the other targets had finished. The ARM Linux
worker's Firefight MT JIT browser renderer was killed by the kernel OOM killer
while its four targets were running together. The kernel journal at
2026-11-25 20:13:34 PST records exhausted RAM and swap and the renderer's
`anon-rss:3849840kB`; Chromium logs `Tab Killed` at the same time. Earlier Wine
Win16Mutex waits do not establish a deadlock: the recorder reached its final
dialog before the host killed the renderer. The browser parent remained alive,
so the old runner waited its full 900-second phase timeout before retrying.
This is a host resource failure, not evidence of a Firefight demo defect.

Build 7 completed all 64 browser cases across Linux x64 (28), Mac ARM64 (24)
and Linux ARM64 (12), with four targets overlapping in every demo group and
one group at a time per worker. The browser stage took 28.42 minutes. The two
browser retries were Bang's filesystem transfer and Deadlock's Information
dialog; both are described here. All 102 native app/benchmark runs completed,
with only Win64 F16 requiring a retry for the known mixer fault. All browser
inputs were verified against automation42 and filesystem48. These are observed
results for that build, not proof that the remaining intermittent faults are
fixed.

Build 9, using automation43 and filesystem48, passed all 64 browser cases:
28 on Linux x64, 20 on Linux ARM64 and 16 on Mac. All four targets overlapped
within each demo, with one demo group per worker. The app stage took 36.96
minutes; 62 cases passed first attempt. Daytona/Linux MT retried after waiting
for Mode Select, and F16/ARM MT retried after its mixer fault. All 102 native
app/benchmark runs passed (180 final phases); Mac F16 needed three attempts
and Windows ARM64 F22 needed two. The latter had matched every screenshot but
remained at the final Exit menu. All four Deadlock and Firefight Mac cases
passed first attempt. Four Deadlock filesystem transfers failed and were
retried from the beginning; all recovered with verified SHA-256 before the
first app attempt. All 64 archived manifests and harness hashes matched the
build inputs. Console lines can interleave: count archived native phase results
as well as `OK` lines, since one OpenTTD success appeared inside a unit-test line.

Build 13, using automation48 and filesystem48, passed all 132 native
app/benchmark runs and all 84 browser cases. Every browser case passed on its
first attempt: 32 on Mac, 28 on Linux ARM64 and 24 on Linux x64. All four targets
overlapped within each of the 21 demo groups, with one group per worker at a
time. SimCity and SimTower passed on all six native platforms and all four
browser targets without retries. Native Linux x64 SWGB retried its transient
mission checkpoint, corrected in automation49; native Win64 F16 retried
the known mixer fault. Both clean retries passed. The complete build took
70.5 minutes.

Emscripten unit-test compilation no longer runs the legacy Linux
`killall -9 python3` / `killall -9 firefox firefox-bin` cleanup. Build 8 started
from the harness push while a separate ARM qualification was running; that
cleanup terminated the qualification process. The interrupted run is not an
application result. Each unit test already uses an isolated Firefox profile,
an emrun-owned browser PID and bounded runtime. Cleanup must stay scoped to
the launched process rather than every process with the same executable name.

Native Windows app automation has separate `Windows Win32 Automation` and
`Windows Win64 Automation` stages in the automation parallel group. Each reserves
one `windows` worker and runs the app suite for that architecture, preserving
the Java runner's existing per-game thread pool. With
both Windows machines available, they can each take one architecture. Keep one
executor per machine; if only one is available, the stages run sequentially.
Each architecture uses its own workspace (`@Win32Automation` / `@Win64Automation`)
for checkout, writable game roots, process cleanup and filesystem cache. Reports
and archived diagnostics retain the architecture and the actual worker identity.

Windows Win32/Win64 Cinebench runs in the separate `Windows Cinebench` stage
on `windowsPerformance`. Keep that label only on the existing benchmark machine
and retain its `windows` label for ordinary builds and app automation. Additional
Windows machines can use `windows` without changing which machine contributes
the historical Cinebench scores. The dedicated stage still publishes the
`windowsPerf` stash consumed by `Performance`; Windows ARM64 is unchanged.
Keep one Jenkins executor on the benchmark machine so its other jobs cannot
run alongside Cinebench.

Windows app workers can set the Jenkins node environment variable
`BOXEDWINE_NATIVE_GRAPHICS_PROFILE=native-nvidia` for NVIDIA recordings. The
existing Intel worker defaults to `native-intel`; each architecture uses the
profile of the worker assigned to it. Each Windows app/benchmark stage checks out its own
workspace so it can run on a different worker from the compilation stage.
Run the agent in an active logged-in desktop session for native graphics.

The December 7 local NVIDIA qualification on DESKTOP-IH1GF8J (RTX 4070 SUPER)
passed all 57 apps on Win32 and all 57 on Win64 with automation93, filesystem55
and the unchanged build80 runtimes. Win32 passed first attempts in 19.0 minutes;
Win64 completed in 31.5 minutes, with MechCommander2 passing attempt2 after its
mission rendered without the HUD. That frame is consistent with the documented
cinematic-timer defect; this run did not capture the internal timer fields.
The final attempts passed all 226 phases and 1,374 screenshot checkpoints.
All packaged app files and the runtime/filesystem hashes remained unchanged.
No game patch, recording change or additional automation ZIP was required.
Evidence is in `test-results/windows-native93/qualification.json`, including
all attempts; the first run interrupted by concurrent tmp cleanup is excluded.

Jenkins builds the four recorder runtimes once on `emscripten && linux64`, then
releases that executor and creates a shared queue of the 202 enabled app/mode
cases. Each online `emscripten` worker gets one node reservation for its browser
pool. Keep **one Jenkins executor per machine**: the browser slots reuse that
reservation, so Cinebench and other Jenkins tasks cannot overlap the pool.
Worker names are discovered at the start of this stage; adding a Linux or macOS
worker with the browser dependencies and appropriate platform labels needs no
Jenkinsfile edit. Workers added after discovery participate in the next build.

`emscripten_worker_resources.py` calculates the browser slot count as
`max(1, min(floor(logicalCPUs / 2) + 1, floor(physicalRAM / 4 GiB)))`.
There is no subtraction from the RAM limit. The current machines report 15 slots
on Linux x64, 3 on Linux ARM64 and 6 on Mac. These are initial concurrency limits,
not measurements of each browser's actual peak memory consumption.

An app can further limit concurrency for a sensitive target with
`max_parallel_cases`, for example `{"st": 4}`. This counts all browser cases
on that worker, including the constrained case itself. The dispatcher lets
existing work drain before starting that case and retains the lower limit until
it finishes. Other workers keep their own capacity. Waiting lanes use Jenkins's
quiet `waitUntil` step and refill when capacity becomes available; the CPU/RAM
limit still applies to workers with fewer slots. Movies ST uses this setting
to limit competing browser work to four cases including Movies while it loads
the studio. All four F-22 browser modes use the normal worker slot limit.

For native automation, only 3DMark06 on Linux ARM64 reserves all runner slots
with `-exclusive-tests` to limit peak memory use. F-22 on macOS and Force
Commander on Windows ARM64 run alongside the other apps.

Each worker restores all runtimes and prepares its shared asset cache once,
before starting its slots. A free slot atomically claims the slowest eligible
pending case from `emscripten_automation_scheduler.groovy`. It immediately
takes another case when finished, without waiting for other modes of that demo.
Priority uses that worker's latest completed case time from up to three prior
builds, including retries; another worker's known estimate is the next fallback,
then the app's phase timeout budget. Capacity and historical inputs are archived
under `automation-results/BUILD/workers/`. The queue belongs to this Pipeline
run; only serializable data and non-yielding ownership updates are used.

Build 58 exposed a default-sandbox rejection of the `LinkedHashMap(Map)` copy
constructor before any browser case started. Registration now copies history
with a map literal and `putAll`; scheduler errors use the permitted
`Exception(String)` constructor. No controller script approval is needed.
The standalone Pipeline regression can also sandbox the actual dispatcher by
setting `-Dboxedwine.test.jenkinsSandbox=true` on its Java invocation. Its
classpath must then include Jenkins's extracted `WEB-INF/lib` jars, the WAR's
`executable/winstone.jar`, and the installed `script-security` and `caffeine-api`
plugin jars. This runs outside Jenkins and exercises normal claims, refill,
ownership checks, input rejection and worker failures using `GenericWhitelist`;
the ordinary Groovy-only test invocation remains supported. Real Pipeline
execution is still required to qualify CPS persistence and browser concurrency.

Each case retains its install/play phases and clean retries in one Python runner
on one worker. Browser profiles, server ports and result directories are isolated;
runtime and prepared assets are read-only during the pool. Target/preparation
failures mark the build failed while other workers continue; user aborts propagate.
Pending cases without a surviving compatible worker fail explicitly at the end.
An interrupted case cancels further queue claims, including when the durable
shell reports exit 130 or 143 instead of throwing a Pipeline interruption.
Pending cases remain recorded and the build fails explicitly; they are never
treated as completed tests. Artifact/reporting errors preserve the original
interruption so `catchError` cannot turn an abort into another case assignment.

To keep ARM's three slots useful for lighter work, Daytona, Movies, Diablo II,
Links2003, Monkey Island, MechWarrior3, Force Commander, Descent3 and 3DMark05
are routed to `emscripten && (linux64 || macArmv8)`. Movies' previous ARM-only
pin is removed; its existing Intel and Metal browser profiles remain selected
automatically. Deadlock and Firefight retain their existing non-ARM restriction.
The objective is throughput: each enabled case runs once, not once per platform.
The following historical notes explain why the former ARM serialization rules
were introduced; the current routing policy supersedes those rules.

Daytona also runs its four targets sequentially on Linux ARM64, while retaining
parallel targets on Linux x64 and Mac. In automation build 19, four concurrent
Daytona installers exhausted the ARM worker's 16 GB RAM and 8 GB swap. The kernel
killed the MT JIT Chromium renderer at the same timestamp reported by the
runner's `renderer_terminated` diagnostic. That target passed on its second
attempt after the other installers finished. The scheduling setting reduces
peak memory without changing the demo, recording, references or retry policy.
An isolated qualification using build 19's exact runtimes and asset pins passed
all four targets sequentially on this worker, with fresh install/play roots and
one attempt per target (all eight phases returned 111). The ST run overlapped
the last Jenkins Movies group; MT, ST JIT and MT JIT ran after that group finished.

Force Commander also runs its four targets sequentially on Linux ARM64. In
build 43, its concurrent group caused five kernel out-of-memory kills of
Chromium renderers, each using roughly 2.6â€“3.9 GiB of anonymous resident memory.
The JIT target exhausted all three attempts; ST and MT JIT passed after retries
as the other browsers released memory. This scheduling change keeps its four
targets parallel on Linux x64 and Mac and preserves its recordings, reference
images and demo files. MT also exhausted its attempts: two phase timeouts, then
a recording timeout with the exit-confirmation dialog visible while waiting for
the briefing menu. The separate Space-key intro recording is still undergoing
ARM qualification. All five pipeline scenarios and 21 runner tests pass with
the scheduling change; fresh ARM replay is pending.

The manifest's optional `agent_labels` map constrains individual demo groups.
Firefight and Deadlock select `emscripten && (linux64 || macArmv8)`: the current Linux x64
worker has 64 GB RAM and the Mac has 24 GB, while the ARM Linux worker has 16 GB
and exhausted both RAM and its 8 GB swap during these groups. All four targets
still run in parallel on the selected worker. The 19 ordinary demos remain eligible for
all three workers. Review this expression when adding or resizing workers;
it describes the current machines' memory capacity, not a CPU architecture
requirement of the demo.
Two fresh Firefight install/play rounds on the 24 GB Mac, each running all four
targets concurrently with the build 5 runtimes and automation42, passed all
eight cases without retries. Build 4 had also passed the four-target Firefight
group on Linux x64.

Deadlock's four-target local ARM qualification also exhausted memory, after
the overlapping Jenkins build had been stopped and its orphaned qualification
browsers had been removed. At 2026-11-25 22:55:52 PST, the kernel killed its JIT
playback renderer with `anon-rss:4075552kB` and only 672 kB of free swap remaining.
The runner reported `renderer_terminated` promptly. The installer had passed;
this is a separate resource failure, not evidence against the recording or demo.

Small stashes distribute the runner and all four runtimes. Each worker keeps
the downloaded ZIPs and prepared overlays in its dedicated `@EmscriptenApps`
workspace. Before launching a demo's targets, Jenkins restores the stashes and
runs `--reuse-prepared --prepare-only` once. The four concurrent runners use
`--prepared`, which only verifies and reads the cache; downloads and repackaging
never race the other targets. Installed files and browser
profiles are still fresh for every attempt. Each case selects an available local
HTTP port and archives its own results under its build number, target and app.
Workers need Python 3.9+ and Chrome or Chromium; Linux discovers the browser in
`PATH`, while macOS also checks the usual application bundles. Fedora ARM64 uses
the `chromium` package. Only the compile worker needs the Emscripten SDK.

On Windows, a Chrome child can briefly retain a profile-cache file handle after
`taskkill` returns. Profile cleanup retries sharing violations for at most five
seconds, confined to that attempt's temporary profile. Persistent cleanup errors
still fail the runner; application exceptions are preserved. A real open-file
Windows regression covers this delay. The three Jenkins browser workers use
Linux or macOS, so this correction primarily affects local Windows testing.

`results.json` and `junit.xml` report every completed app/target combination.
Each phase retains `console.log` and `result.json`; each attempt has `chrome.log`.
The runner monitors Chromium's own `Tab Killed`/`Tab Crashed` diagnostics for the
automation origin, records `renderer_terminated` and the browser error, and
starts a fresh retry promptly even when the browser parent survives. Browser
exit and phase timeout failures also receive explicit reasons. GPU-process
restart warnings and application console messages are not treated as tab
failures.

Build 6 exposed a separate Mac HTTP transport failure before Bang started:
all four filesystem responses ended with `OSError: [Errno 55] No buffer space
available`, and the browsers reported `TypeError: Failed to fetch`. A later
download from the same live server returned the complete 216,616,614-byte file.
Build 7's first socket-level recovery attempt still needed one Bang MT JIT
retry: the engine could not open the downloaded filesystem ZIP. The original
browser bytes were not retained, so the exact corruption in that run is not
known. A stronger regression reproduces a flaw in that recovery: an `ENOBUFS`
error can hide a consumed prefix even when using `send` instead of `sendall`.
Apple's [sendit implementation](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/uipc_syscalls.c)
only converts partial sends into successful byte counts for `ERESTART`, `EINTR`
and `EWOULDBLOCK`, not `ENOBUFS`. Replaying an unknown prefix can corrupt an
otherwise complete HTTP response. The socket-level retry has been removed.

The automation client now checks the size and SHA-256 of both `app.zip` and
`filesystem.zip` before mounting their bytes. The server supplies pins computed
from the verified prepared files. Failed transfers restart the entire response,
at most three times with short backoff; each failure and successful hash check
is retained in the phase console log. These transfer retries happen before the
guest starts and are distinct from a fresh installation/playback attempt.
Persistent archive setup failures report `archive_setup_failed` without waiting
for a guest exit or attempting to flush an uninitialized root. Callback/mount
failures are not retried as downloads. The HTTP regression exercises four
concurrent partial-send failures; client tests reject interrupted, truncated
and wrong-hash responses and verify the retry limit. No demo, recording,
filesystem or system networking setting changed.
All four Bang targets on Mac passed concurrently, on their first application
attempt, after each filesystem download was deliberately interrupted once and
then replaced with a same-size wrong-hash response. Only the third, verified
response reached the guest. Persistent interruption stopped after three
transfers and reported `archive_setup_failed` in 1.90 seconds including runner
cleanup, rather than waiting for the 900-second phase timeout. The earlier
socket-level recovery fails the stronger partial-send regression; the corrected
server and client pass it.
Recorder timeouts also retain `failed.bmp`, `failed_diff.bmp` and
`failed-screen.bmp`. `inputs.json` records the pins and runtime hashes.
Jenkins archives these artifacts and publishes the JUnit results. Preparation
and execution are local operations and do not upload assets or results.

Harness regression checks:

The browser runner prepares each phase's client, token, output directory and
launch URL before publishing them together under its state lock. Result handlers
wait on that publication before returning the next navigation. Delayed POST
bodies are revalidated against the current phase, and acknowledgements from a
finished attempt cannot navigate into its retry. HTTP regressions force each of
these interleavings; no recording or filesystem update is needed.

```sh
python3 -m unittest discover -s tools/jenkins -p test_emscripten_automation.py -v
python3 -m unittest discover -s tools/jenkins -p test_emscripten_worker_resources.py -v
node --test tools/jenkins/test_emscripten_automation_client.mjs
groovy tools/jenkins/test_emscripten_automation_pipeline.groovy
groovy tools/jenkins/test_cinebench_pipeline.groovy
groovy tools/jenkins/test_windows_automation_pipeline.groovy
```

# Browser unit-test shutdown

The Emscripten unit-test targets use `project/emscripten/boxedwine-test-runner.js`
with `-sEXIT_RUNTIME=1` instead of the SDK's `--emrun` JavaScript hooks. They
still run through the pinned SDK's `emrun` server. In Emscripten 5.0.7 the SDK's
`addOnExit` hook precedes `FS.quit()` and its final stdout flush. The test client
uses the later `Module.onExit`, acknowledges queued output in order, then sends
one exit notification. Browser cleanup belongs to `emrun --kill-exit`.

Jenkins still requires both a zero exit status and the `0 tests FAILED in ...`
summary. Failed log delivery produces a nonzero exit; crashes and missing exit
notifications remain bounded by the existing timeouts. Automation targets keep
their existing SDK hooks.

Regression checks, with the pinned emsdk activated:

```sh
node --test project/emscripten/testBrowserTestRunner.mjs
python3 project/emscripten/test_test_runner.py -v
python3 project/emscripten/test_build_config.py -v
```

The Firefox checks use isolated profiles and fixtures whose final summary is
buffered or emitted during filesystem teardown, in both ST and MT modes. Set
`BOXEDWINE_FIREFOX` to the Firefox executable if it is not on PATH. `WORKSPACE`
controls the temporary fixture/profile parent, as in Jenkins (use a location
visible to the browser when its package isolates `/tmp`). Jenkins runs the
JavaScript checks before each unit-test build and the Firefox checks once in
the ST build.

# Web package in the Jenkins build

The Emscripten stage runs `tools/jenkins/package-web.sh` from
`project/emscripten` after the four normal builds. It creates `Deploy/Web`
for the `web` stash. The main build ZIP includes that folder directly.
The publisher reads only the players in `Web/www/{st,st-jit,mt,mt-jit}`
for the hosted demo pages and continues to reference shared demo assets.

The Linux x64 worker uses Go 1.24+ if available. Otherwise the helper
downloads a checksum-pinned Go SDK to the worker's user cache under
`${XDG_CACHE_HOME:-$HOME/.cache}/boxedwine/web`. Pinball is cached there
after verification. Set `BOXEDWINE_PINBALL_ZIP` to use an existing local
copy. Go is only needed to build the launchers.

The build records the engine commit's web filesystem version, filename,
size and SHA-256 in `Web/launchers/filesystem.json`. The first local launch
downloads the numbered ZIP into `Web/www/data/`. If the download fails,
the launcher prints the URL and exact destination. The same instructions
are in `Web/README.txt` and `Web/www/guide.html` for manual hosting.
The [offline release](../../project/emscripten/buildInstructions.md#package-the-offline-web-demo)
continues to include the verified filesystem.

# Local Build Site

`local-build-site.sh` builds a local copy of the Boxedwine web demo site so Emscripten builds can be tested in a browser before publishing anything.

The script mirrors the existing public build site, builds single-threaded, multi-threaded, single-threaded JIT, and multi-threaded JIT Emscripten outputs, places those outputs into the same layout used by the published site, regenerates the demo pages, and starts a local static server with the headers required by the multi-threaded builds.

## What It Does

1. Syncs an existing build site into a local folder.
   - If `BUILD_SITE_REMOTE` is set, it uses `rsync` from that remote.
   - Otherwise it falls back to `wget` from `https://boxedwine.org/builds/`.
2. Hydrates demo assets for local use.
   - Demo app ZIPs and `demos.json` are refreshed when the public files are newer; unchanged local files are retained.
   - The web filesystem comes from `https://boxedwine.org/v2/75/TinyCore15Wine11.0-web.zip`. The release manifest pins its exact size and SHA-256.
   - A demo selects GDI with `"directDrawRenderer": "gdi"` in `demos.json`. The generated launcher sets the registry before running the executable or existing batch file. Other demos retain Wine's default renderer without a registry command.
   - Each app ZIP, or overlay ZIP list when no app ZIP is present, gets its own persistent Wine root and D: drive in IndexedDB. Games on the same origin keep separate registries, settings, and saves; the same game shares its storage across all four runtime modes and subsequent builds.
   - Existing full `TinyCore15Wine11.0.zip`, `boxedwine.3.zip`, and `boxedwine.gdi.3.zip` selections are migrated to the current web root when it is available; GDI selections become a launch setting. Old published ZIPs and build pages remain available.
   - A demo can set an app-specific Wine compatibility version with `"windowsVersion": "win98"`. The generated launcher sets that version before starting the executable, without changing other demos.
3. Validates every filesystem root referenced by `demos.json` against
   `tools/buildWine/webgl_filesystems.json`.
   - The patch series, declared filename, archive size and SHA-256, full ZIP CRC, PE32 DLLs and
     imports, GL SONAME links, `ld.so.cache`, and renderer registry settings must all match.
   - Validation runs before the four Emscripten builds, so a missing, stale, or damaged public
     root stops the local workflow before the expensive compilation step.
4. Builds the Emscripten web targets from `project/emscripten`.
   - `make release`
   - `make multiThreaded`
   - `make jit`
   - `make multiThreadedJit`
5. Copies the web build outputs into the existing demo runner layout:
   - `project/emscripten/Deploy/Web/SingleThreaded`
   - `project/emscripten/Deploy/Web/MultiThreaded`
   - `project/emscripten/Deploy/Web/SingleThreadedJit`
   - `project/emscripten/Deploy/Web/MultiThreadedJit`
6. Runs `tools/jenkins/build_site.py` against the local site directory.
7. Starts `project/emscripten/server.mjs` with:
   - `Cross-Origin-Embedder-Policy: require-corp`
   - `Cross-Origin-Opener-Policy: same-origin`
   - `Cross-Origin-Resource-Policy: same-origin`

The local workflow does not upload or publish anything.

## Prerequisites

Run this from WSL. The default build uses the same
[branch SDK pin](../../project/emscripten/emsdk-version) and
[installation helper](../../BUILD.md#emscripten) as Jenkins.
Use `--emsdk DIR` to test a different local toolchain explicitly.

The script expects these tools to be available in WSL:

```bash
bash
make
node
python3
rsync
wget
```

## Basic Usage

From PowerShell:

```powershell
wsl bash -lc 'cd /mnt/c/BoxedwineGPT && tools/jenkins/local-build-site.sh'
```

When it finishes, open:

```text
http://127.0.0.1:8000/
http://127.0.0.1:8000/demos/
```

## Faster Local Iteration

Local builds now reuse each mode's compiled objects. The makefile records
compiler identity and compilation/link settings as separate dependencies.
Changed flags (including `WASM_PROFILING`) invalidate the affected build
configuration; changed headers and link inputs are tracked normally. Removing
a source or deleting a generated `.js`/`.wasm` also forces the necessary work.
The first build after introducing configuration tracking recompiles existing
objects that have no configuration record.

Use `--clean-build` (or `LOCAL_BUILD_SITE_CLEAN_BUILD=1`) for a full rebuild.
It cannot be combined with `--skip-build`. Build logs include `BUILD_TIMING`
records for download, root validation, each mode's compilation/link/copy,
and site generation. The link phase includes Emscripten's Wasm optimization;
these records do not yet split the compiler's internal optimizer/linker steps.

The underlying makefile supports `make jit BUILD_PHASE=compile` followed by
`make jit BUILD_PHASE=all` for the same separation. Ordinary `make jit` still
builds the complete output.

Dependency and workflow checks use fake tools and do not run an emulator or
GPU workload:

```bash
python3 project/emscripten/test_build_config.py -v
python3 tools/jenkins/test_local_build_site.py -v
```

Reuse the already mirrored site and already built Emscripten outputs:

```powershell
wsl bash -lc 'cd /mnt/c/BoxedwineGPT && tools/jenkins/local-build-site.sh --skip-sync --skip-build'
```

`--skip-sync` deliberately bypasses the public demo ZIP and `demos.json` refresh.

Game storage starts fresh when switching from the older shared `/root` and
`/d_drive` databases. Those old databases are preserved but are not imported into
the new game databases. Desktop/upload launches without an app or overlay ZIP
still use the original storage. `storage=memory` disables persistence for a launch.

The launcher derives storage names from archive names, so renaming an archive
starts a separate game profile. Changing the Wine filesystem ZIP or runtime mode
does not reset a game's profile.

Run the launcher storage tests with:

```bash
node --test project/emscripten/boxedwine-shell.test.cjs
```

Generate the site without starting a server:

```powershell
wsl bash -lc 'cd /mnt/c/BoxedwineGPT && tools/jenkins/local-build-site.sh --skip-sync --skip-build --no-server'
```

Preview what would run without changing files:

```powershell
wsl bash -lc 'cd /mnt/c/BoxedwineGPT && tools/jenkins/local-build-site.sh --dry-run'
```

## Common Options

```text
--site-dir DIR        Local website directory
--mirror-url URL      Public site mirror URL when BUILD_SITE_REMOTE is unset
--branch NAME         Branch name recorded in the generated site
--build-number NUM    Build number recorded in the generated site
--emsdk DIR           Emscripten SDK directory
--buildfiles-dir DIR  Extra web files copied like Jenkins
--demo-root-config FILE
                      Pinned filesystem manifest used to validate demo roots
--host HOST           Local server host
--port PORT           Local server port
--skip-sync           Reuse the existing local website directory
--skip-build          Reuse existing Emscripten Deploy/Web outputs
--clean-build         Recompile from scratch instead of reusing objects
--no-server           Generate the site but do not start a server
--dry-run             Print the workflow without changing files
```

## Useful Environment Variables

```text
BUILD_SITE_REMOTE          remote build site (SSH host:path for publishing)
BUILD_SITE_SSH_KEY         SSH key used with BUILD_SITE_REMOTE
BUILD_SITE_MIRROR_URL      fallback public mirror URL
LOCAL_BUILD_SITE_DIR       local generated site directory
BUILD_SITE_DEMOS_SOURCE    local-build-site.sh source directory for demo ZIPs and demos.json
BOXEDWINE_ZIP_URL          local filesystem download URL; optional versioned URL override for publishing
BUILD_SITE_DEMO_ROOT_CONFIG
                           pinned filesystem manifest used to validate demo roots
BUILD_SITE_SINGLE_THREADED_DIR
BUILD_SITE_MULTI_THREADED_DIR
BUILD_SITE_SINGLE_THREADED_JIT_DIR
BUILD_SITE_MULTI_THREADED_JIT_DIR
                           override Emscripten web runner directories
BUILD_SITE_PUBLIC_URL      public URL written into generated links
BUILD_SITE_KEEP            number of builds to keep per branch
EMSDK_DIR                  Emscripten SDK directory
HOST                       local server bind host
PORT                       local server port
```

## Output Locations

```text
project/linux/Deploy/LocalBuildSite/
project/emscripten/Deploy/Web/SingleThreaded/
project/emscripten/Deploy/Web/MultiThreaded/
project/emscripten/Deploy/Web/SingleThreadedJit/
project/emscripten/Deploy/Web/MultiThreadedJit/
```

The generated local site and server log/pid files are local runtime artifacts and should not be checked in.

## Validate Demo Roots Only

To verify the current downloaded roots and `demos.json` without building Emscripten or changing
the generated site:

```powershell
wsl python3 tools/jenkins/build_site.py `
    --site-dir project/linux/Deploy/LocalBuildSite `
    --demo-source project/linux/Deploy/LocalBuildSite/demos/apps `
    --validate-demo-roots-only
```

This command requires each referenced root filename to have an exact profile in
`tools/buildWine/webgl_filesystems.json`. If the public downloads are older than the pinned
profiles, upload the current roots first; do not bypass the validation.

Revision 59 publishes both filesystem variants at `/v2/59/`. It fixes installer
dialog flashes and requires the accompanying Boxedwine Background=None mapping
fix. It retains initialized prefixes, Wine update timestamps, the flood-fill fix
and v63 WebGL DLLs. Source and build records remain outside the runtime archives.
Both archives, `/v2/latest` and the hosted catalog were verified after publication.
Only the full and web ZIPs and hosted catalog were uploaded; source and build
records remain local. The symlink now targets `59`.
Revision 60 provides the captured-cursor fix at `/v2/60/` for master. Both ZIPs
match the original revision 60 hashes. The separate 26R2 publication uploaded
both ZIPs and `filesV2.xml` to `/v2/26R2/` without changing `/v2/latest`.
The default manifest verifies the exact release hash. Newly generated build
pages on master derive `/v2/75/` from the profiles' `publication_directory` field,
which is separate from the filesystem revision. Older manifests without that
field continue to use their filesystem revision as the publication directory.
Existing published build pages retain their original filesystem pins.
MechCommander 2 also requires the engine presentation fix in `39a6f6599` or later;
changing the filesystem alone does not update an older browser engine.

## Stopping The Local Server

If the script was started by the helper workflow and wrote a pid file:

```powershell
wsl bash -lc 'kill $(cat /mnt/c/BoxedwineGPT/tools/jenkins/local-server.pid)'
```

Or find the process manually:

```powershell
wsl bash -lc 'ps -ef | grep "project/emscripten/server.mjs" | grep -v grep'
```

## Jenkins Publish Script

`publish-build-site.sh` is the Jenkins-side publishing workflow. It reads a small
metadata snapshot from `BUILD_SITE_REMOTE`, generates the new build pages locally,
and uploads the new runners, artifacts, logs and pages. It does not mirror old
build payloads or download/copy demo and filesystem ZIPs for each build.

The publishing host needs Python 3 as well as SSH/rsync. The standalone
`publish_site_state.py` helper runs over SSH stdin, without installing a script
on the host. It reads branch/build JSON, `demos/apps/demos.json`, ZIP directory
entries (for app/overlay detection and executable fallback), and screenshot
hashes. Archive payloads remain on the server. Failed builds skip demo inventory.

New demo launch links use the existing shared `demos/apps/<name>.zip` archives
and images. The filesystem URL defaults to the publication directory and filename pinned in
`tools/buildWine/webgl_filesystems.json`, currently
`https://boxedwine.org/v2/75/TinyCore15Wine11.0-web.zip`. Each build records that
specific URL; updating the release pin affects subsequent builds only. To keep
an older demo payload available, publish a changed demo under a new filename
and update `demos.json`; overwriting a shared filename affects builds linking to it.

Published launch links use site-relative paths for assets on the same origin,
such as `rootBase=/v2/75/` and `overlayBase=/builds/demos/apps/`. External asset
hosts retain absolute URLs. Links include `appBase` only when an `app` archive
is selected and `overlayBase` only when an `overlay` archive is selected;
launches using both keep both bases. Build identities remain in the links and
the per-build manifest.

Publication uploads a partial site and never uses `rsync --delete`. Under the
existing publication lock, it records which branch/build directories were
retired by pruning, uploads successfully, then removes only those directories.
Shared assets and retained historical builds are preserved. `BUILD_SITE_KEEP`
defaults to five retained builds per branch. Existing per-build archive copies
are not migrated; they disappear through normal build retention.

Pull request builds use Jenkins' `PR-<number>` names. Retention keeps those
builds and their demos while the PR is open and removes both after it closes or
merges. Open PRs are queried from GitHub; an unavailable or invalid response
preserves PR builds until a later successful query. The default repository is
`danoon2/Boxedwine`; `BUILD_SITE_GITHUB_REPOSITORY` can override it.
PR demos have their own build page and do not replace the shared default demo
page. If an older PR publication replaced that page, maintenance redirects it
to the newest retained successful non-PR demo build.

Run `publish-build-site.sh --prune-only` periodically from a trusted checkout
with the same `BUILD_SITE_REMOTE` and SSH configuration to refresh the index and
remove closed PRs even when no build is publishing. It uses the same publication
lock, snapshot and scoped deletion as a normal publish. A normal build publish
also performs retention; old Jenkinsfile checkouts need the updated publisher to
avoid removing PR pages.

The root `Jenkinsfile` packages artifacts only after a successful build. Its
`post/always` handler still publishes after an earlier test or compile failure,
or a packaging failure, even when no build stashes exist. Failed, unstable, and
aborted builds show an **Error Log** link instead of ZIP downloads or demos.
Historical failures with no saved log show **Log unavailable**.

The handler captures the console output available at publication time using
Token Macro's `tm('${BUILD_LOG, maxLines=2147483647, escapeHtml=false}')` and passes
the UTF-8 file as `BUILD_SITE_LOG`. Token Macro is already a dependency of the
email-ext plugin used by this Pipeline; no additional API credential or Groovy
script approval is needed. The snapshot includes packaging errors, but cannot
include later publishing or notification output. Failed publications require an
existing `BUILD_SITE_LOG` and skip artifact copying, demo downloads, and demo
validation, preserving the previous successful demos.

These changes apply to new runs using the updated Jenkinsfile. Previously missed
builds need their console logs and original build metadata passed through the
publisher separately; updating the Jenkinsfile does not backfill them.

Regression checks (the shell tests require POSIX bash and rsync):

```bash
python3 tools/jenkins/test_build_site.py -v
python3 tools/jenkins/test_publish_build_site.py -v
python3 tools/jenkins/test_publish_site_state.py -v
groovy tools/jenkins/test_publish_pipeline.groovy
```

The Groovy check executes the actual Jenkinsfile's `post/always` code with mocked
Pipeline steps. It covers early failures, missing stashes, ZIP/archive failures,
successful builds, and a publishing worker without a checkout. It makes no
network connections and does not start a Jenkins build.

The local development script still downloads and validates the filesystem for
offline/local demo testing:

```text
https://boxedwine.org/v2/75/TinyCore15Wine11.0-web.zip
```

and save it as:

```text
demos/apps/TinyCore15Wine11.0-web.zip
```

The Jenkins publisher uses the pinned manifest's archive and WineD3D identities,
without opening or revalidating the released filesystem on each build. Release
archives must be validated when published and kept unchanged at their versioned
URLs. Locally supplied runtime files are hashed and their copies are checked.

`demos/apps/demos.json` selects the demos shown by Jenkins and local builds.
The shared and per-build galleries use the Family PC theme in `demo_site/`.
Click a screenshot to try ST-JIT, or use the four direct links to compare
runners. List view shows the archive name and program. Search, type, sort
and layout are saved in the page URL. Older manifests inherit missing
`type` (Games, Apps or Benchmarks), `genre`, `year` and optional `displayTitle`
from `demos.example.json`. The active manifest still controls launch settings.

Halo Trial uses the installed trial files at the top level of `halo.zip`
and the gameplay thumbnail `images/halo.png`. Launch `halo.exe` with
`-novideo -vidmode 640,480,60` on a 640×480 desktop. Keep `registry=gl`
and `wine-override=nomono`. Filesystem 72 gives the game window X11 focus
after the startup warning closes. In the player, select **Capture mouse**
and check that you can turn all the way around in The Silent Cartographer.
Press Esc to release the pointer.

Each mode's `boxedwine.html` opens the Family PC player. It forwards the
original query to a same-origin frame, keeping the runner beside its Wasm,
workers and local ZIP files. The frame's filename contains the SHA-256 of the
generated runner HTML, so changes to that HTML affect the graphics build ID.
The bridge runs between `boxedwine-shell.js` and `boxedwine.js` and reports
downloads, window creation, errors and log output to the surrounding page.
Open **Troubleshooting** for the console and **Launch settings** to inspect
the build parameters or open the original runner with its own controls.

The generated player caches complete ZIP downloads in browser Cache Storage
on HTTPS or localhost. Branches, builds and runner modes under the same
origin and demos directory share entries. Each filesystem key includes the
pinned version and SHA-256. Multiple versions can coexist, even with the
same ZIP filename. Each demo key includes the filename, size and a revision
derived from ZIP member names, sizes and CRCs. The server reads only the ZIP
directory when collecting this metadata. No payload transfer is needed for
publication. Use a new filename when replacing a published demo so historical
builds can still download the original.

The player leaves saved games, JIT modules, disc media and range requests
alone. If storage is blocked or full, the demo can still run. To force a
fresh download, remove the relevant entry under `boxedwine-jenkins-v1:` in
the browser's Cache Storage inspector. Run the cache tests with
`node --test tools/jenkins/test_demo_cache.mjs` on Node 18 or newer.

Both 3DMark03 and 3DMark05 set `urlParams.extract` to `"1"` so their demo archives
are extracted before Wine starts instead of repeatedly decompressing large DAT
files during random reads. Preserve these flags when refreshing the catalog.

The **Joystick** tab on both demo indexes lists games with
`"supportsController": true` in the demo manifest. These titles also appear
under **Games**. Use `?type=Joystick` to link directly to the filtered list.
The same flag enables controller detection and **Wait for controller** in
the web player. Add the flag to `demos.example.json` after verifying that
controller input works in the game. Older server manifests inherit this
flag by archive name. An explicit
`false` in the server manifest overrides it.

Use the optional `controllerSetup` field for game-specific steps. The player
links to these instructions from the controller bar. In Halo, open **Settings
→ Gamepads** and select the controller from **Available Devices** on the
right to add it to the profile. Then use **Settings → Controls Setup** to map
the buttons.

In Need for Speed: Hot Pursuit 2, open **Options → Controller Options** to
change the controller mappings.

In Nitemare 3D, open **Configure Game → Hardware**. Highlight **Joystick**,
press **Space** to enable it, then select **Save**.

In Descent 3, open **Options → Config → Joy/Mouse** to assign axes and
buttons. For a Nintendo Switch Pro Controller connected via USB on Windows,
use Firefox 155 or newer. Earlier versions can report phantom button presses
even while the controller is idle. See [Mozilla bug 1704419](https://bugzilla.mozilla.org/show_bug.cgi?id=1704419).

For F-16, press a controller button while the game loads. If the game has
already started, select **Wait for controller** and choose **Restart**.
The player remembers this setting per game in the browser. Downloads proceed
normally, then Wine waits for a button press or stick movement. Input during
downloads counts if the controller stays connected. **Start anyway** skips
the wait once. Run the player tests with
`node --test tools/jenkins/test_demo_controller.mjs`.

Keep the interactive F-16 demo on `registry=gl` with Glide enabled. The
automation recording uses GDI and explicitly disables Glide for software
rendering. Copying its raw `-env` argument into the web catalog leaves Glide
enabled because the browser launcher expects a quoted `"NAME:value"` parameter.
With GDI, psVoodoo cannot create its Direct3D 9 device and crashes in
`glide2x.dll` when loading the mission. To check a catalog update, select
Quick Mission, accept Combat Air Patrol and its briefing, then check the
runway, F1 cockpit and F2 HUD.

The F-16 web overlay includes the [automation workaround](#f16-audio-mixer-race)
that sets Wine's audio driver to an empty string. Keep that workaround in
automation only. The interactive launch sets `HKCU\Software\Wine\Drivers\Audio`
to `oss` before running `web-f16.bat` on every launch, including when the
browser reuses a saved prefix. Check for menu music and the tower's takeoff
clearance. The original mixer can still crash intermittently on exit.

The Jenkins examples use `audioFreq=22050` for F-16 and F-22 for compatibility
with filesystems through revision 66. Starting with revision 67, Wine converts
the voices to the default web rate of 11025 Hz. To check F-22 without the
override, start Quick Mission, accept Tophat and its briefing, then listen
for the tower's takeoff clearance. It should take about 1.5 seconds.
Spherejongg's two startup voices should last about 0.61 and 1.08 seconds.

Keep `audioFreq=22050` for Motorhead. It writes directly to a 22050 Hz
DirectSound primary buffer (`DSSCL_WRITEPRIMARY`). With filesystem 67,
the default 11025 Hz device rejects that format and the race is silent.
Check the countdown and engine sounds in both the automatic and playable races.

Removing an entry retires it from newly generated pages while leaving its ZIP
available for historical links. Old ZIPs are not automatically listed or opened
when a manifest is present; an empty manifest selects no demos. Local folders
without a manifest retain automatic ZIP discovery. For System Shock 2, list only
`SystemShock2Demo-r2.zip`, and remove the obsolete `SystemShock2Demo.zip` entry
entirely, including any old `hidden` flag.

`BOXEDWINE_ZIP_URL` can override the download source for local validation. For
Jenkins it changes only the launch URL and must retain the pinned version directory
and filename. `BUILD_SITE_DEMO_ROOT_CONFIG` selects a different manifest.

Newly generated demo builds retain `graphics-builds.json` beside their build
index. Every launch link includes a `buildid` that identifies the supplied
commit label, execution mode, all five runtime files, the root ZIP and its
WebGL `wined3d.dll`. The full SHA-256 values remain in that JSON file. An
unknown source commit or dirty state stays unknown; a commit label alone
does not establish the provenance of an existing runtime binary.

For published demos, `graphics-builds.json` records `filesystemSource.url` and
`verification: release-manifest` to distinguish the pinned release metadata from
an archive examined locally. The local development generator continues to
validate and preserve its own root/application ZIPs. Existing historical sites
are not rewritten or assigned retroactive identities.

## Wine graphics CI

`run_graphics_ci.py` runs the complete configured four-mode Wine graphics grid
against immutable inputs, then independently audits results, full browser logs,
cleanup and suite coverage. It preserves the first failed attempt and reports
unrun groups as failures. The wrapper does not build, download or publish inputs.

Create a JSON file on the test worker using these fields. Paths are absolute
or relative to the configuration file. Replace the example paths and hashes
with a reviewed input set; do not regenerate expected counts from CI output.

```json
{
  "schema_version": 1,
  "filesystem": "inputs/TinyCore15Wine11.0-web.zip",
  "tests_archive": "inputs/wine_tests_graphics.zip",
  "tests_archive_sha256": "REVIEWED_ARCHIVE_SHA256",
  "baseline": "inputs/expected.json",
  "baseline_sha256": "REVIEWED_BASELINE_SHA256",
  "divergences": "inputs/webgl-test-divergences.json",
  "builds": {
    "single-threaded-non-jit": "runtime/st",
    "single-threaded-jit": "runtime/st-jit",
    "multi-threaded-non-jit": "runtime/mt",
    "multi-threaded-jit": "runtime/mt-jit"
  },
  "timeout_seconds": 1800,
  "headless": true
}
```

The baseline already pins the root, divergence manifest and executable bytes.
The two additional hashes pin the complete test ZIP and the baseline itself.
The runner records every runtime file's hash before and after execution.
Keep the immutable build manifests identifying the source revision and local
changes alongside the runtime directories; a checkout revision alone does
not establish the provenance of an existing Wasm binary.

Run from the repository root with Python 3.10+ and installed desktop Chrome:

```powershell
python tools/jenkins/run_graphics_ci.py --config C:/ci/graphics.json --output tmp/graphics-preflight --prepare-only
python tools/jenkins/run_graphics_ci.py --config C:/ci/graphics.json --output tmp/graphics-full
```

Preflight returns zero when inputs validate, writes `state: prepared` with
`passed: false`, and produces no JUnit results or browser launch. The real run
returns zero only after both audits and the unchanged-input check pass. It
retains `inputs.json`, `command.json`, `status.json`, `artifact-audit.json`,
`coverage-audit.json`, `junit.xml` and each group's complete matrix artifacts.
Expected upstream failures still require their exact Wine exit status; they
are not general failure allowances.

The per-group timeout includes startup and fifteen seconds of cleanup
observation. A full run may take many hours on the interpreter. Stop-on-failure
does not erase partial group logs. Investigate a failure before deciding on a
new run; never merge duplicate successful retries over the original evidence.


`graphics.Jenkinsfile` is an opt-in Pipeline definition. Configure a dedicated
Windows GPU worker with label `boxedwine-graphics-windows` and one executor,
then point a Pipeline from SCM job to `tools/jenkins/graphics.Jenkinsfile`.
Set `BOXEDWINE_GRAPHICS_CONFIG` to the reviewed JSON file and optionally set
`BOXEDWINE_GRAPHICS_PYTHON` (default: `python`). The template schedules a weekly
Sunday run, serializes overlapping builds and archives JSON/log/XML artifacts
even after failure. Keep immutable inputs outside workspace cleanup.

Validate Chrome acceleration and the worker account in a manual job before
enabling its schedule. The template has not been deployed or validated on a
Jenkins worker by these local changes. Run the lightweight wrapper checks with
`python tools/jenkins/test_graphics_ci.py`; they use synthetic artifacts and
launch no browser, emulator or compiler.

## Application-only overlays

`prepare_demo_overlay.py SOURCE.zip OUTPUT.zip --include PATH --report REPORT.json`
creates a deterministic ZIP containing explicitly selected regular files under
`home/username/.wine/drive_c/`. Repeat `--include`; use a trailing slash to select
a directory. Both output paths must be new. The report records source and member
hashes and omitted paths. Packaging does not validate the application's startup.

### Age of Empires Trial

`prepare_aoe_demo.py` repackages the public trial from
`https://www.boxedwine.org/boxedwine/apps/aoe.zip`. It checks the source SHA-256
before packaging, retains all 128 game files, and adds only a launcher and the
trial's installation/DirectPlay registry entries. It does not copy a user's
Wine registry, settings, or saves. Both output paths must be new.

```bash
mkdir -p tmp/aoe-demo
wget -O tmp/aoe-demo/source.zip https://www.boxedwine.org/boxedwine/apps/aoe.zip
python3 tools/jenkins/prepare_aoe_demo.py tmp/aoe-demo/source.zip \
    tmp/aoe-demo/aoe-overlay.zip --report tmp/aoe-demo/package.json
python3 -m unittest discover -s tools/jenkins -p test_prepare_aoe_demo.py
```

Copy `aoe-overlay.zip` into `demos/apps/` and merge its entry from
`demos.example.json` into `demos/apps/demos.json`. Add a gameplay thumbnail at
`demos/apps/images/aoe-overlay.png`. Use the same files for the local site and
the configured `BUILD_SITE_REMOTE`; the next local refresh picks up the published
assets, and the next successful Jenkins publish includes all four runtime modes.
Updating the example manifest alone does not deploy assets.

Keep `registry=gdi,winxp`, `resolution=1024x768`, and `bpp=32`. The shared GDI
preset also disables the WebGL WineD3D profile, which AoE's paletted DirectDraw
surfaces need. The desktop remains 32-bit. The overlay launcher imports the
game's registry entries and sets its installed C: working directory before
starting `empires.exe`; launching the bare public ZIP from D: omits that setup.
Use the web v34 filesystem and a runtime containing the shared GDI preset fix.

The 2026-11-13 smoke test used the published `james/web_gdi` build 3 ST JIT
runtime and v34 web filesystem with fresh in-memory storage. It reached the
main menu, campaign selection, and a rendered **Bronze Age Art of War** scenario.
All four generated mode links and their published archives were checked; the
interactive gameplay check covered ST JIT.
The exit check did not observe the Wine process finishing within 25 seconds
after leaving the scenario; the test browser was closed explicitly. This smoke
test verifies startup and rendered gameplay, not clean application shutdown.

### Max Payne Demo

`MaxPayneDemo.zip` is a ready-to-run application archive. Use the supplied ZIP
unchanged (136,027,034 bytes, SHA-256
`1b5ac32661c3c061a93ce34874bf54569ac35e6056e9406d9ed891374d4f7461`).
It includes `MaxPayneDemo.exe`, the game's data archives, and its runtime DLLs.
It needs neither an installation overlay nor the GDI preset.

Place it at `demos/apps/MaxPayneDemo.zip`, merge the matching entry from
`demos.example.json` into `demos/apps/demos.json`, and place its gameplay
thumbnail at `demos/apps/images/MaxPayneDemo.png`. Use the same assets for local
generation and Jenkins publication. Launch with `app=MaxPayneDemo.zip`,
`p=MaxPayneDemo.exe`, `resolution=1024x768`, and `bpp=32`, using the v34 web
filesystem. The game first opens its settings window; choose **Play**.

The native UI catalogues use the same ZIP with `InstallType=Zip` and
`ShortcutExe=MaxPayneDemo.exe`. Their source URL is
`https://boxedwine.org/builds/demos/apps/MaxPayneDemo.zip`.

The 2026-11-13 ST JIT smoke test with published `james/web_gdi` build 3 and
the v34 web filesystem reached the tutorial and accepted movement input.
All four published mode links resolve to the verified archive. Interactive
gameplay testing covered ST JIT.

### SimCity 3000 Demo

`Simcity3000Demo.zip` is the supplied ready-to-run archive, unchanged:
123,939,643 bytes, SHA-256
`3d8f1e949a171487b4827d18c723c5ab37b7084cda81cd33f886a7b1496928be`.
It contains the demo and its DLLs/data under `SC3/`; no installer or installation
registry overlay is added.

Place it at `demos/apps/Simcity3000Demo.zip`, merge its entry from
`demos.example.json` into `demos/apps/demos.json`, and copy the gameplay thumbnail
to `demos/apps/images/Simcity3000Demo.png`. The same files serve local generation
and Jenkins publication. Use `app=Simcity3000Demo.zip`, `p=SC3/sc3demo.exe`,
`registry=gdi`, `resolution=1024x768`, and `bpp=32` with the v34 web filesystem.
The shared GDI preset disables the WebGL WineD3D profile. The game selects
800x600 when opening its interactive tutorial, demonstrating a mode switch
from the initial desktop. Close the tutorial and use the Run Simulation arrow
to explore the demonstration city.

The 2026-11-13 ST JIT check used published `james/web_gdi` build 3 with fresh
in-memory storage. It verified the tutorial, mouse controls, advancing dates,
population growth, and rendered city development. Exit and Wine cleanup both
returned zero; cleanup exceeded the first 30-second observation window and was
confirmed by a subsequent observation. Other browser modes and native gameplay
on each platform were not exercised by this smoke test.

Native UI catalogue 15 uses the same archive with `InstallType=Zip`,
`ShortcutExe=sc3demo.exe`, Wine 11.0, and GDI rendering. The launchers locate the
executable inside `SC3/`. The hosted legacy catalogue and homepage demo catalogue
also reference this archive.

`automation48.zip` adds the `simcity` recording from the same unchanged portable
demo. The single Play phase checks the tutorial, selects the road tool, drags
a new road through the commercial zone, and checks both the road and the $50
construction cost. It then runs and pauses the simulation, confirms Exit and
waits for normal process shutdown. Animated traffic, buildings and simulation
dates are excluded from the reference crops.

The expanding transport and options menus can still be animating when the next
click arrives. Earlier Win64 and MT JIT runs respectively missed road selection
and Exit. The final recording checks the expanded menus and the road preview
before continuing, retaining the original road, cost and exit assertions.

The final recording passed twice with fresh roots/profiles on Win32, Win64,
ST, MT, ST JIT and MT JIT, with all six targets concurrent in each round:
12 cases, no retries, and exit code 111 throughout.
The archive contains the original source-file hashes, recording/runtime hashes
and phase results in `automation/provenance/simcity48.json`. The full Wine 11
revision 48 filesystem and shared GDI registry preset remain unchanged.

### 3DMark2001 SE

Install the cached `3DMark2001SE.exe` (SE build 330) through native Boxedwine into
a fresh writable root, using the current full Wine filesystem. Keep the default
`C:\Program Files\MadOnion.com\3DMark2001 SE` destination. Allow the installer's
texture conversion to finish, select **Purchase Later** for the free edition,
disable **View Readme**, and finish setup before packaging.

From WSL, package that writable root:

```bash
python3 tools/jenkins/prepare_3dmark2001_demo.py \
    tmp/3dmark2001-demo/installed-root \
    tmp/3dmark2001-demo/3dmark2001se.zip \
    --report tmp/3dmark2001-demo/package.json
python3 -m unittest discover -s tools/jenkins -p test_prepare_3dmark2001_demo.py
```

The helper retains the installed application, converted textures, help and local
runtime DLLs. It adds `C:\3dmark2001se.bat` to set the working directory before
launching. Wine/Linux libraries, global registry hives, installer caches, logs
and saved benchmark results are excluded. Output ZIP and report paths must be
new; retain the report's file hashes with the ZIP.

Copy `3dmark2001se.zip` into the site's `demos/apps/` and merge only its entry
from `demos.example.json` into that directory's `demos.json`, preserving the
other demos. The generator detects it as an overlay, like `c3.zip`.
Keep `urlParams.resolution` at `1024x768` and `urlParams.bpp` at `32` for both
local and build demo links. 3DMark's default benchmark mode is 1024x768x32,
and the WebGL backend advertises only the current desktop mode. Starting at
640x480 makes 3DMark fall back to 640x480x16, even with a 32-bit desktop.
Place the demo thumbnail at `demos/apps/images/3dmark2001se.png` as well.
Validate startup and a rendered scene with the web filesystem and a fresh game
profile before publishing. Updating `demos.example.json` alone does not deploy assets.

For Jenkins, put the same ZIP and merged manifest in the configured
`BUILD_SITE_REMOTE` site's `demos/apps/`, or supply a complete demo asset directory
via `BUILD_SITE_DEMOS_SOURCE`. The next successful publish generates all four
launch modes and preserves the ZIP with the build. Local regeneration can reuse
the existing runtimes with `BUILD_RESULT=SUCCESS tools/jenkins/local-build-site.sh
--skip-sync --skip-build --no-server`; `SUCCESS` is required to generate demo links.

The 2026-10-30 smoke test with the v23 web filesystem and the existing MT JIT
runtime reached the main menu without importing registry hives. The cinematic
**Demo** reported that render-to-texture support was unavailable. **Benchmark**
reached the Car Chase loading screen, then remained black during the smoke test;
a rendered scene and complete benchmark run have not been validated.

### 3DMark03

`3dmark03.zip` is based on the 284 application files and eight SystemInfo
files extracted from the UI sample's `3DMark03_v360_1901.exe`.
The installer SHA-256 is
`86d7f73747944c553e47e6ab5a74138e8bbca07fab8216ae70a61ac7f9a1c468`.
The browser package is 180,022,286 bytes, SHA-256
`dbf2e6f2ce7c328896e88189c3172cb2c942657e40edaba83dd32720647301a3`.
The November 21, 2026 refresh replaces `fmod.dll`; the other 292 archive entries
are unchanged. It contains no global Wine registry, saves, or installer cache.
The native UI sample still uses the original installer.

The launcher `c:/3dmark03.bat` registers the bundled 32-bit `FMSI.dll` and
`FMSIX.dll` before starting `3DMark03.exe` from its application directory.
These are the original SystemInfo components supplied separately inside the
installer; omitting them leaves startup waiting at the splash screen. No
graphics override, application patch, or filesystem update is required.
The starting desktop is 1024x768 at 32-bit with the existing v37 web filesystem.

Set `urlParams.extract` to `"1"` for this demo. The shared browser launcher
extracts the complete application archive before starting Wine and does not
keep the demo ZIP mounted. The Wine root ZIP stays compressed. In particular,
this avoids repeatedly inflating the 449 MiB `3DMark03.dat` when Mother Nature
seeks through it. No change to the distributed demo ZIP is needed.

The shared Jenkins assets are `demos/apps/3dmark03.zip`, its entry in
`demos/apps/demos.json`, and `demos/apps/images/3dmark03.png`. The publisher picks
them up on the next successful build, using the shared archive and versioned
filesystem URLs. Do not copy them into existing published build directories.
The local demo index exposes all four runtime choices. The homepage catalogue
adds a Benchmarks entry using ST JIT and the same archive; its four featured
homepage games are unchanged.

This demo archive has no enforced SHA-256 pin; the checksum above records its
current identity. Normal local site sync refreshes changed archives, while
`--skip-sync` retains the local copies. The server allows browser caching for
two days; after replacing the shared ZIP, disable the browser cache and reload
to test the new bytes immediately.

Browser ST JIT testing of the original package verified startup, mouse input, animated Wings of Fury
rendering, returning to the menu after stopping the benchmark, and application
exit with Wine cleanup. The thumbnail is captured from the browser test.
With `extract=1`, a fresh local Chrome test verified all 293 extracted members,
the original DAT checksum, and a complete Mother Nature run returning to the
results dialog. Its first terrain draw took 67 seconds, compared with 256
seconds in the earlier compressed-ZIP baseline on the same machine. These
times exclude download and Wine startup. A full benchmark run, the remaining
scenes, and the other three browser runtime modes have not been validated.

## Disc demo media

The shared browser shell accepts `cdrom=e:filename.iso` and `cdromBase`.
For Jenkins demos, `cdromBase=../../../../apps/` resolves the disc from the
shared `demos/apps/` directory. The local generator copies ISO media into that
directory when its input directory differs, without making per-build copies.
Publication uses existing server assets; adding a disc is a separate upload.

## System Shock 2 demo

`SystemShock2Demo-r2.zip` is a portable archive of the 37 original game files from
the supplied `SHOCK2.EXE` demo's `shock/` directory. It launches `shock2.exe` at
`resolution=640x480&bpp=32`, with the normal WebGL renderer and no GDI preset or
registry overlay. The game chooses a 16-bit mode; keep the desktop at 32-bit.
Use filesystem 35 or newer for WebGL's 16-bit mode enumeration. Choose New Game,
a difficulty, and continue through the introduction to enter training.

The local and published filesystem-35 snapshots retain the existing four
browser runtimes from `james/web_gdi/5`. Each has a new graphics identity pinned
to the final v35 web ZIP. Older build pages retain their original root ZIPs.
The homepage uses the same filesystem and ST JIT only. Catalog 16 adds the same
portable payload and the original game's icon to the native UIs.

The November 14 correction adds the empty `current/` directory created by the
original installer. Without it, leaving training crashes at `shock2.exe+0x15b80c`
when saving `current/CAMPAIGN`. All 37 game files remain byte-for-byte identical
to the source download. The revised browser ZIP is 72,624,275 bytes, SHA-256
`53f49d1e8dd746216e8374a38b9dc8f0d37cade594561521aa0cfe564b38b9da`.
The user confirmed the previously failing transition works with the directory.

Catalog 44 replaces the native portable recipe with the original setup files in
`SystemShock2DemoSetup.zip`; native UIs launch `setup.exe` with Windows 98 selected
and select `shock2.exe` after installation. Browser overlays must not be reused
as native installer packages. See the [native installer packaging rules](../../resources/DEMO_CATALOG.md#native-installer-packages).

The local and published `system_shock2__demo/20261114` snapshots reuse the runtime
and filesystem bytes from `links2003__demo/20261114`. Homepage ST JIT and the
current Jenkins/local demo lists select the revised browser ZIP. Demo discovery
scans ZIP files in the active source folder; it has no per-entry visibility flag.
Keep superseded packages outside that folder to avoid duplicate cards. The local
obsolete ZIP has been moved to test artifacts. The hosted original remains
unchanged and needs separate cleanup before publishing with the simplified
discovery code. All previously published files and four runtime ZIP links were
checked; a new browser playthrough was not repeated for that package correction.


## SimTower demo

Use the original `towerdmo.zip` demo installer (SHA-256
`409b3c1bb7614216a2708c687f9664f75539107419ba0b5c5654d70e7d410bb2`).
Install to its default `C:\SIMTDEMO` directory in a fresh Wine root, then package
only the demo and the WinG/sound support files installed into Windows:

```sh
python3 tools/jenkins/prepare_simtower_demo.py /path/to/installed/root \
  /path/to/demos/simtower-demo-overlay.zip --source /path/to/towerdmo.zip \
  --report /path/to/simtower-package.json
```

The packer pins every original file, uses deterministic ZIP metadata, and omits
Wine's global registries, caches, shortcuts, and saved towers. The browser entry
launches `c:/simtower-demo.bat` at 800x600 with a 32-bit desktop. The overlay is
needed for the WinG and sound DLLs under `windows/system`; no shared filesystem
update is needed. Follow the on-screen instructions to build a lobby and rooms.
This is a time-limited interactive tour, not the full game.

Native UI catalogues use the original installer so it can install those DLLs
in the application's Wine prefix. Keep the existing `sim-tower` catalogue ID.

Wasm JIT builds need the Win16 fixes for narrow immediate values and signal
delivery from interpreter-backed segment instructions. The November 13, 2026
`simtower__demo/20261113` snapshot includes them. Verified the ST JIT demo by
placing and expanding a lobby, building offices, advancing the tutorial, and
exiting through File > Exit with Wine cleanup observed. The installer also
completed and the interactive tour ran with the native Linux engine.

`automation48.zip` adds the `simtower` automation test using the original
installer files, with separate Install and Play phases. Setup installs the
demo and its WinG/sound support into a fresh prefix at `C:\SIMTDEMO`. The
recording closes the Maxis shortcut folder while waiting for setup completion
and shutdown; Explorer can reopen it after the completion checkpoint.
Gameplay places and expands a lobby, builds two offices, verifies the tutorial
has advanced to stairs and the offices are rendered, and exits through File >
Exit. No installed prefix, saved tower or modified demo files are packaged.

The installer exposed a Boxedwine recorder bug: a window beginning one pixel
above the desktop was clipped without advancing the source image row. The
displayed guest image was correct, but the recorder buffer was shifted down by
one row. New recordings use `VERSION=3`; their recorder buffer advances the
source row when clipping negative Y. Version 2 playback retains its historical
pixels so existing recordings remain compatible. Both new demos use version 3.
The same unmodified SimTower reference image failed before the fix and matched
afterward on all six rebuilt targets.
The unchanged BassTour installer/gameplay and Castle of the Winds recordings
also passed on Win32 and ST JIT after the fix.

The final recording passed two fresh install/play runs on each of Win32,
Win64, ST, MT, ST JIT and MT JIT: 12 complete cases and 24 phases, with retries
disabled and exit code 111 throughout. Source-file, recording and runtime
hashes, the engine patch and per-phase results are embedded in
`automation/provenance/simtower48.json`. No Wine or filesystem update is needed.
Together with SimCity, the suite now has 21 demo groups and 84 browser tests.
Both new demos are eligible for all three browser workers; each demo's four
targets run in parallel on its assigned worker.

## Even More Contraptions demo

The Incredible Machine: Even More Contraptions Demo (2001) is distributed as
`EvenMoreContraptionsDemoSetup.zip` for the native UI catalogues. This ZIP retains
all 11 original installer files from the supplied `Downloads/demo/Contraptions`
directory. Its SHA-256 is
`b9a1d7ce1c873252934128ded1a6aaaad8a1cd96138101bb82bf17468f30fbd5`
and its size is 19,234,536 bytes. Run `Setup.exe`, keep the default destination,
and select `EvenMore Demo.exe` after setup. The catalogue uses the original
executable icon, Wine 11.0, GDI rendering and an 800x600, 16-bit desktop.

The preparation tool used for this release verifies both the original installer and the complete installed game
tree. It packages seven unchanged files, including the empty original INI, with
deterministic ZIP metadata. No Wine registry, system DLLs, installer cache or
user saves are included; no overlay or registry launcher is needed. The browser
ZIP is 17,452,540 bytes, SHA-256
`98a0d1876db90453b0c3f9f17effad605384ac5edc7e7d890da25068596b26ac`.

The browser entry launches `EvenMore Demo.exe` with `registry=gdi`,
`resolution=800x600` and `bpp=16`. Click through the opening demo screens and
choose **Play Contraptions**. A 32-bit starting desktop produced a blank screen
in this test; the 16-bit preset displayed correctly. ST JIT testing reached the
Mice & Cheese tutorial, placed cheese, ran/stopped the simulation, returned to
the menu and observed a running audio context with nonzero stereo samples.
Clean application exit was not confirmed during that smoke test.

The local and published `contraptions__demo/20261113` snapshots retain the
existing SimTower-tested runtime bytes, filesystem 35 and graphics provenance.
Other engine modes retain their links but were not retested for this demo.
The homepage uses the same package with ST JIT and an actual gameplay thumbnail.
All 48 new or changed published files were downloaded and SHA-256 verified.

`automation45.zip` adds `contraptions` to both the native and browser automation
suites. It installs the original demo in its default directory, enters the
Mice & Cheese tutorial, places the cheese and cat, verifies the solved-puzzle
message, returns to the menu and exits through both closing demo screens.
The launch files use the same 800x600, 16-bit GDI setup. The recorder waits for
a menu crop covered by the loading panel and explicitly dismisses the first-run
goal dialog. Gameplay uses `PRESSDURATION=100`: the default one-second presses
did not reliably place the pieces. Play and Exit clicks have `WHILEWAITING`
recovery while retaining the next screenshot assertion.

Two fresh install/play rounds passed locally on Win32, Win64 and all four
browser targets with no whole-test retries (12 complete cases, exit code 111).
A separate Win32 run deliberately omitted the initial Play click and still
solved the puzzle and exited through recovery. The archive preserves the other
16 apps, their recordings, the runner and every original demo file. It requires
no engine, Wine or filesystem changes. That addition brought the suite to 17
demo groups and 68 browser tests, with this demo eligible for all three workers.

## Force Commander demo

The supplied `ForceCom/FocomDemo.exe` is the original 2000 demo self-extractor,
SHA-256 `18a90e3856e907d570174e95727dc2894a2c09057dfac86c299d5bf010fd2b56`.
Its original 16-bit InstallShield launcher stalled at 100% in the tested native
Windows and Linux environments. The bundled 32-bit setup engine, unpacked by
setup as `_INS0432._MP`, completed installation when copied unchanged to
`INSTALL/SETUP32.EXE` beside the original installer files. Its SHA-256 is
`12a2929a615924e212490f4ef3a1cbb36ecebddafea0f358991a0fc57b7cab84`.
The native UI installer ZIP preserves all 68 extracted files plus that engine.
It installs normally; native UIs do not receive a preinstalled game.

Install into an isolated prefix and retain the 62 pristine installed files under
`C:\Program Files\LucasArts\Force Commander Demo`, excluding `Install/DeIsL1.isu`.
Keep the original `Resource/Options/FoCom.opt`; exclude user settings and saves.
The preparation tool used for this release checks the self-extractor, all original installer file hashes, the
32-bit setup engine and the complete pristine game tree. Both ZIPs have
deterministic metadata. The native `ForceCommanderDemoInstaller.zip` is
81,610,386 bytes, SHA-256
`21dd032e4e6663dacfa0f5d55d747271aaa82496ba94fecf29400280d296c803`.
The browser `force-commander-demo-overlay.zip` is 80,798,787 bytes, SHA-256
`3954b25c518d36d9e8bd9987ae7c8ca256b231a85169f505ee8b388285b955c1`.
It contains the 62 game files and a launcher importing only Force Commander's
installation registry entries. No global Wine registries, system DLLs, installer
caches or user saves are included.

The browser runs `c:/force-commander-demo.bat` with an 800x600, 32-bit desktop and
normal Direct3D rendering. Choose **Single Player**, then **Proceed** after the
briefing; Escape skips the briefing and dismisses mission objectives. The game
uses relative mouse input; use the player's **Capture mouse** control when needed.
ST JIT testing reached Assault on Ruul, moved the camera and selected units.
Native Windows testing reached the briefing and produced stereo PCM audio.
A complete mission and the other browser engine modes were not tested.

The local and published `force_commander__demo/20261113` snapshots retain the
SimTower-tested runtime bytes, filesystem 35 and graphics provenance. Jenkins
mirrors the published `demos/apps` payload and manifest on subsequent builds.
The homepage uses ST JIT, the same overlay and an actual battlefield thumbnail.
No engine or filesystem change is required for this demo.
All 53 new or changed public files were downloaded and SHA-256 verified after
publication. The generated homepage grid and all three theme previews include
the new entry; both Jenkins/local indexes have the four expected runtime links.

## Steel Soldiers demo

The native `SteelSoldiersDemoSetup.zip` preserves the original files from the
supplied `SteelSoldiers` installer directory. It is 58,434,428 bytes, SHA-256
`4a0668a43002cbf3c6fd559fdbca1d0e1b4c418db44f287206ab41a6dffa6de6`.
Run `Setup.exe` in a fresh Wine 11.0 prefix. Native catalogues use this installer
and select `Demo/demo.exe` after installation, without a preinstalled prefix.

The preparation tool used for this release verifies the installer hash and all 1,344 installed files, rejects
modified game data and user saves, and adds a working-directory launcher. No
global Wine registry, system DLLs, installer cache or game-specific registry
entries are needed. The deterministic browser overlay is 55,945,555 bytes,
SHA-256 `ef0a9be2e576733c3dd63cdb6c395904c6297c9e891ff5ada07815e1fdfca856`.

The browser runs `c:/steel-soldiers-demo.bat` with an 800x600, 32-bit starting
desktop. Choose **Single Player**, then **A Surprise Party**. Escape skips the
opening camera tour; Home centers the camera on your base. The game renders
with Direct3D. Its separate `zsetup.exe` utility requires the absent MFC42.DLL;
the game continues with default graphics settings. This limitation is noted in
the native catalogue description.

Native Windows testing completed setup, reached the mission, selected a unit
and confirmed nonzero stereo PCM audio. ST JIT testing reached the mission,
selected units, moved a jeep, issued the scatter command and changed the camera
zoom. A complete mission and the other browser engine modes were not tested.
The native renderer emits repeated WineD3D light-state warnings; the browser
test did not emit those warnings. Retain this distinction when investigating
native rendering or performance.

The local and published `steel_soldiers__demo/20261113` snapshots retain the
existing runtimes, filesystem 35 and graphics provenance. Jenkins mirrors the
published payload and manifest. The homepage uses ST JIT with a gameplay
thumbnail. No engine or filesystem change is required for this demo.

## World of Goo demo

The native `WorldOfGooDemoSetup.zip` contains the supplied original
`Demos.WorldOfGoo.exe`, unchanged. The ZIP is 32,801,046 bytes, SHA-256
`e65bae7079fc7c53abca9e9217b9fad29a137acd6195492b0509b86b270fe2e0`.
Run the original installer in a fresh Wine 11.0 prefix. Native catalogues use
this installer and select `WorldOfGoo.exe` after installation.

The preparation tool used for this release verifies the installer and all 1,208 installed game files, rejects
modified files, and adds a working-directory launcher. The package excludes
Wine's global registry, installer caches and user-created saves. No additional
registry entries or system DLLs are required. The deterministic browser overlay
is 34,025,542 bytes, SHA-256
`997027fe99a60a28be11994f0113173d255f7dd40118322ee53220eee33f1ae2`.

The browser runs `c:/world-of-goo-demo.bat` with an 800x600, 32-bit desktop.
Create a profile, select Chapter 1, then drag goo balls into connected structures.
This original 2008 build uses Direct3D. Native Windows testing completed setup,
reached interactive puzzles, and confirmed nonzero stereo PCM audio. Browser
ST JIT testing reached the first puzzle and connected goo balls. A complete
playthrough, native Mac/Linux gameplay and the other browser modes were not
tested.

The local and published `world_of_goo__demo/20261113` snapshots retain the existing
runtimes, filesystem 35 and graphics provenance. Jenkins mirrors the published
payload and manifest. The homepage uses ST JIT and a gameplay screenshot.
No engine or filesystem change is required for World of Goo.

## The Settlers IV demo

The native `SettlersIVDemoSetup.zip` contains the supplied `thesettlers4_demo.exe`
and `readme.txt`, unchanged. It is 99,893,156 bytes, SHA-256
`753dd49c6fd643c33adc8844401f96f2c2922faae5e4ad70335005dccd268296`.
The original installer completed in a fresh Wine 11.0 prefix; optional Acrobat
and Blue Byte Game Channel were skipped. Native catalogues run that installer
and select `S4.exe` afterward, without a preinstalled game or Wine prefix.

The preparation tool used for this release verifies the source installer hash and all 86 retained game files.
It excludes generated game settings, runtime logs, user saves and the uninstall
log. It adds a working-directory launcher and only the game's installation key,
`HKLM\Software\BlueByte\Settlers4-Demo` (path, program, language and version).
Wine's global registries are excluded. The deterministic browser overlay is
86,768,767 bytes, SHA-256
`5c22061eaf98045bb97e0b3f67c6e1d055dd573d83b2c59a493462f707e84805`.

The browser runs `c:/settlers4-demo.bat` with an 800x600, 32-bit starting desktop.
The game uses DirectDraw menus and Direct3D landscape rendering with its default
settings. Click through the two opening screens, then choose **Tutorial** and
**Tutorial 1**. Space advances the instructions; right-drag moves the camera and
Home returns to the settlement. No GDI preset or extra DLL override is required.

Native Windows testing reached the first tutorial and produced nonzero stereo
PCM audio. ST JIT testing verified tutorial loading, animated settlers, keyboard
input and camera movement. A complete mission, multiplayer, native Mac/Linux
gameplay and the other browser modes were not tested.

The local and published `settlers4__demo/20261113` snapshots retain the existing
runtimes, filesystem 35 and graphics provenance. Jenkins mirrors the published
payload and manifest. The homepage uses ST JIT with a gameplay screenshot.
No engine or filesystem change is required for this demo.

## The Movies demo

Native UI catalogues use `TheMoviesDemoSetup.zip`, containing the 130 original
setup-media files extracted from the supplied `The_Movies_Demo.exe`. The outer
self-extractor fails with `c0000018` in the tested native build; running the
unchanged extracted `setup.exe` completes installation. The native package is
299,295,796 bytes, SHA-256
`b2a49aa41711433b97e668d22e3c84e8e7ce38aa139b2893622253138f0dfe9f`.
The original EXE is 299,440,640 bytes, SHA-256
`c3f0e8bf5b369495092be11714b28bace464f8dfa6c9d067f8898771719c7860`.
Native UIs launch `setup.exe`, then select `MoviesDemo.exe`; they do not receive
a preinstalled game. The recipe uses Wine 11.0 and an 800x600, 32-bit desktop.
The game chooses its own resolution after hardware detection.

Native testing reached the studio tutorial, with nonzero stereo PCM audio, and
the user independently started a game successfully. The application's original
icon and the supplied demo readme's requirements are included in catalogue 40.

The preparation tool used for this release preserves all 123 original game files and adds a launcher plus only
the game's installation path, version and language registry values. It excludes
Wine's global registry and installer files. The reproduced overlay is
288,652,228 bytes, SHA-256
`25468f60c20c41f53d5800eb4555ae41ddbefa88e9acd2b369f44f552546a8cb`.
Browser ST JIT reaches the studio tutorial with filesystem 35. The user verified
mouse capture in Chrome; gameplay and camera movement were observed there.
Choose Game, then Tutorial, and capture the mouse for the game controls. The
in-app browser could render the menu but its mouse capture did not work in this
test. This was not reproduced in Chrome. Browser audio PCM, a full tutorial, and
other browser modes have not been tested.

The local and published `the-movies__demo/20261113` snapshots retain the existing
runtimes, filesystem 35 and graphics provenance. Jenkins mirrors the overlay
and manifest. The homepage uses ST JIT and a screenshot of the studio tutorial.
No engine or filesystem change is needed for this demo.

## Tropico demo

Native UI catalogues use `TropicoDemoSetup.zip`, containing the nine supplied
setup files unchanged (180,848,170 bytes, SHA-256
`110bc8a7caf63ec4074403e34f429423a9fc75acd2238e1f96cf11d05a1e2fe0`).
They run `Setup.exe`, then select `TropicoD.EXE`. They do not contain an installed
game or Wine prefix. The original installer completed in an isolated Wine 11.0
prefix. The user confirmed gameplay and the corrected native cursor.

The preparation tool used for this release verifies all 499 original game files and adds only a working-directory
launcher. It does not import Wine's registry or add system DLLs. Changed settings
or user saves fail its pristine-tree check. The reproducible overlay is
177,740,335 bytes, SHA-256
`7ce0cae800790efa15fa7fdcb11a5e42168734740fa932dbd7f9d9d484332e6a`.
The browser runs `c:/tropico-demo.bat` from a 1024x768, 32-bit starting desktop.
The tutorial can open a 1024x768 window without changing the 800x600 desktop used
by older demo links. With those links, lower clicks are clamped to row 599 and
can activate the radar instead of Rotate. Keep the starting desktop at 1024x768
so the drawing, Wine cursor bounds and input hit testing agree.
Choose Tutorial after the introduction. The tutorial continues as a 50-year game.

The November 24, 2026 Chrome check of `james__mouse_fix_force_commander/3` with
filesystem 47 verified tutorial zoom, lower Rotate and lower-right speed controls
on ST, MT, ST JIT and MT JIT with the 1024x768 starting desktop. ST, ST JIT and
MT JIT presented the full 1024x768 scene; MT selected an 800x600 game canvas.
Record the actual canvas dimensions when comparing screenshots. For a repeat
run, zoom in and out four times, rotate four times, then select the second speed
bar and verify the tutorial advances. Starting the tutorial alone misses this bug.

Earlier native gameplay and audio were checked; native Mac/Linux gameplay has
not been tested. The local/published `tropico__demo/20261113`
snapshots retain the existing runtimes, filesystem 35 and graphics provenance.
The browser shell uses its existing visible host pointer; it does not yet carry
the native cursor fix. The homepage adds the ST JIT demo and a gameplay image.

The native missing cursor required a shared engine fix: advertise depth-1 pixmap
storage to Wine and render monochrome cursor pixels and their transparency mask.
No Tropico preset or Wine filesystem change is needed. See
[the cursor regression notes](../fs_passthrough/x11/tests/README.md#monochrome-cursors).

## Descent 3 Demo 2 qualification

The original `descent3.zip` installs with `Setup.exe` into
`C:\Games\Descent3Demo2`. The launcher can select Direct3D, so this demo is
eligible for browser qualification as well as native tests. The original
installer files and installed game code must remain unchanged.

The Direct3D first-mission crash observed on December 1 is a bug in the demo's
bump-map upload path. The original `main.exe` (SHA-256
`d1d91a98578ba50233bdfdc56a1e171029e7df6dbf0860e0a47c3e9f77b990f7`)
builds a bump-map surface description for map type 2 at `0x0051800e`, but
`0x005180b1` puts the resulting interface into the light-map table. It then
falls through to the bitmap case and passes map type 0 to the upload routine
at `0x00518117`. The saved fault confirms the caller's type was 2, the upload
type was 0, and bitmap slot 0 contained an uninitialized heap pointer. Calling
its supposed `IDirectDrawSurface4::Blt` method at `0x00517ed6` jumps into heap
data. Wine's DirectDraw trace confirms successful creation of the separate
bump-map surface immediately before this invalid call. Selecting Windows 98
compatibility alone reproduces the fault.

The game's existing `-NoMultitexture` command-line option avoids this path in
the local Win64 diagnostic: the first mission renders, Pause works, and the
normal abort/Q-quit flow reaches the demo's closing screen. No executable or
game asset was patched. The qualification candidate uses the launcher's
Direct3D low-detail settings and a fresh pilot created through the game.
Automation67 qualifies this recording on all six native targets and all four
browser targets on each of the three browser workers. See the release notes below.

## MechCommander 2 demo

The native catalogues use the original `MC2Trial.exe` installer and `Readme.rtf`
from `https://boxedwine.org/demos/MechCommander2DemoSetup.zip` (163,257,393 bytes,
SHA-256 `40b0b831c88926733231414dc1707a585a3255ddc545fc341cd8693f967245fe`).
Catalogue 41 selects Wine 11.0, an 800x600 32-bit desktop and the demo's bundled
`dbghelp` / `imagehlp` DLLs. It installs normally into a new application root.

The browser overlay requires filesystem 36's shared DirectPlay startup fixes.
The preparation tool used for this release checks the pinned installer and pristine 261-file game tree, preserves
the original fonts, and adds installation registry entries and a launcher. It
uses the demo's unmodified `minprefs1.cfg` for both `options.cfg` and `orgprefs.cfg`,
including `b AsyncMouse = true`. The graphics settings match the minimum preset
selected by the browser hardware detector, avoiding its first-launch benchmark.
It does not include measured machine data, user saves, global Wine registries,
accepted-license state or experimental Wine DLLs. The original published overlay
is 168,076,096 bytes, SHA-256
`b952c7994c92e23c2df5766ac5acab894f510169607cabcfc1b08d3f5ecc69b6`.
The earlier local AsyncMouse=false overlay was a partial diagnostic workaround;
it is not needed by the RGB565 transfer fix below and should not replace the
published original overlay.

The entry runs `c:/mechcommander2-demo.bat`. Native single-player gameplay was
tested, and the user confirmed the ST JIT browser campaign works in external
Chrome. Its HUD, unit controls and completed first objective were captured.
The automated in-app browser stalled during the introduction; that result was
not treated as proof of a game bug. Multiplayer and native macOS/Linux gameplay
have not been verified. See the DirectPlay probe notes for the fix's scope.

The browser manifest selects `em-env="BOXEDWINE_WEBGL_THREAD_CANVAS:0"` for
this demo. Its movie and game rendering threads share texture names; independent
worker WebGL contexts cannot share those objects and render black despite
working audio. The shared rendering-thread path needs the engine fix that
preserves the default framebuffer between dispatched GL calls and presents it
into the same canvas layer as GDI. The launch parameter alone does not fix older
MT/MT JIT builds. This change does not modify the game or Wine filesystem.
Local Chrome validation reached gameplay and moved a mech on MT, MT JIT and
ST JIT. MT input was slower and needed longer button presses in that test.

Plain ST had an additional black-screen failure with `AsyncMouse = true`.
The game's periodic mouse renderer repeatedly locks and uploads the full front
buffer. The main thread still receives CPU time, but waits on a futex or spins
while the callback is active. Under overload, the callback clears its active flag
for only about 10 microseconds before running again; ordinary scheduler turns
can repeatedly miss that gap. A native Windows timer-overrun probe pinned to one
CPU reproduced the same pattern. The GL uploads contain black pixels before
presentation. Disabling AsyncMouse restored the intro and menu but was only a
partial workaround because mission loading reenables the timer. Shorter turns
and futex-wakeup handoff alone did not fix the failure. Diagnostic scheduler
changes were removed.

Filesystem revision 48 uses Wine WebGL source series v58, which retains packed
RGB565 for matching texture uploads and, when the framebuffer advertises the native pair, readback. This
avoids interpreted per-pixel conversion on both sides of the mouse renderer.
With the original overlay, AsyncMouse=true and normal scheduler, plain ST now
reaches the campaign HUD, selects Flash, accepts a ground move order, and pauses.
The focused 800x600 ST probe measured median transfer costs of 34.9 -> 3.2 ms
for upload and 22.7 -> 6.3 ms for readback; these are not game FPS measurements.
See the [source series](../d3dToWebGL/README.md),
[transfer probe](../testing/wine/tests/webgl_rgb565_probe.md), and local report at
`test-results/mechcommander2-st-conversion-2026-11-24/README.md`.
Both full and web revision 48 archives include this WineD3D DLL.
The engine shared-context presentation fix in `39a6f6599` or later is still required.
Use `storage=memory` for comparisons to avoid retained preferences, and preserve
the literal colon in `em-env=%22BOXEDWINE_WEBGL_THREAD_CANVAS:0%22`; verify the
runtime environment value is `0`.

For a browser smoke test, accept the EULA and verify the intro movie, then press
Escape once and choose **New Campaign**, followed by **Load** for Carver V.
After the mission loads, select Flash in the first HUD portrait and left-click
open ground. Verify the selected mech walks away from the other two. The menu
uses 800x600; the supplied graphics preset switches gameplay to 640x480, so
scale recorded input coordinates using the current canvas dimensions.

The `filesystem__36/20261114` local and published snapshots retain all four
existing SimTower-tested engines with new filesystem/build identities. Jenkins
mirrors the published overlay and manifest on subsequent builds. The homepage
uses only ST JIT and keeps the console collapsed.

### Automation qualification: cinematic timer boundary

The December 1 automation candidate subsequently passed all six native targets
and is included in `automation67.zip`. Browser qualification remains blocked.
Its normal preferences select 32-bit color and disable AsyncMouse; original
installer and game files are unchanged. Those settings do not repair the
following intermittent bug in the demo.

Read-only inspection of an ST JIT failure shows the mission's 3D scene running
with `Camera::inMovieMode = true` and `drawGUIOn = false`. Escape reaches the
game and sets `Camera::forceMovieEnd`, but does not restore its HUD. A second
fresh diagnostic run captures `startEnding = true`, `letterBoxTime = 1.0` and
`frameLength = 0.25`, followed by both `letterBoxTime` and `letterBoxPos` becoming
exactly zero while `inMovieMode` and `startEnding` remain true.

The original executable confirms the cause. `Camera::updateLetterboxAndFade`
at `0x0052b450` skips the ending transition when `letterBoxPos == 0`
(`0x0052b4fe`â€“`0x0052b50f`), and clears cinematic mode only when the updated
timer is **less than** zero (`0x0052b535`â€“`0x0052b555`). Reaching exactly zero
therefore leaves the game permanently in cinematic mode, with its HUD disabled.
These values are exactly representable, so this sequence does not require an
emulation rounding error. This is a demo logic bug, not a missing WebGL HUD draw.
The executable has not been patched, and successful manual browser play does
not establish reliable automation across this timing boundary.

Evidence was obtained from the bundled matching PDB (signature `3b4c986f`, age 3)
and original `MC2Demo.exe`, SHA-256
`55ccdf6f059a6b84c232056da376feaf7814d6a4530532bdca7d289c5d3ae9a5`.
The inspected camera fields are `eye + 0x20c` (position), `+0x210` (time) and
`+0x215` (ending flag); `eye` is at `0x006d4c24`, cinematic mode at `0x006ece08`,
and the HUD flag at `0x0069dd60`. The same candidate subsequently passed fresh
Linux x64, Linux ARM64 and Mac runs with the unchanged native 3D checkpoint.
The final Windows ARM recording also passed a fresh control that omits the
initial Load and minimap clicks, exercising both recovery actions. These native
passes do not repair the browser timing boundary described above.

## Pharaoh demo

The native UI payload `https://boxedwine.org/demos/PharaohDemoSetup.zip` contains
the original files from the supplied `PHARAOH` demo installer folder, unchanged.
It is 77,327,746 bytes, SHA-256
`b3daff52ea8557a29cec2464eaa20c80c9b7b32e0d8edb766129aa7a31172195`.
Run `SETUP.EXE` in a fresh Wine root and keep the default
`C:\SIERRA\PharaohDemo` destination. Skip bookmarks and choose to restart later.
The preparation tool used for this release checks the installer hash and the complete pristine game-file tree.
It preserves the 307 installed demo files, including the supplied tutorial saves,
and adds a launcher with only the game-specific installation registry entries.
It excludes Wine's global registries, installer caches and uninstall log, and
rejects modified files or added user saves. The deterministic overlay is
60,649,304 bytes, SHA-256
`5c6d75f1791922336a31f286001813dd11e393281060f64840c7b0b1b0a62645`.

The browser entry launches `c:/pharaoh-demo.bat` with `registry=gdi,win98` at
800x600 and a 32-bit desktop. Windows 98 compatibility is required for audio:
this demo skips sound initialization when Windows reports an NT platform.
Native PCM capture and the browser AudioWorklet output verified sound with this
setting. Native catalogue 19 also selects Windows 98.
The local and published `pharaoh__demo/2026111303` snapshots retain
the previously tested SimTower runtime and filesystem 35; no engine or filesystem
change is needed. Jenkins mirrors the published `demos/apps` payload and manifest
on subsequent builds. Native catalogues use the installer, not this overlay.

Validated setup with the native Linux engine, then the browser ST JIT build by
entering the first mission, moving around the map, placing houses and observing
settlers move in. Exit and Wine cleanup completed after clicking through the
demo's two closing promotional screens. The homepage uses this ST JIT runtime;
Jenkins exposes the usual four runtime choices.

`automation46.zip` adds the `pharaoh` automation recording using the original
installer ZIP, with all 331 media files preserved. Its three phases configure
Windows 98 using
`winecfg.exe -v win98`, run `SETUP.EXE`, then launch the installed
`PharaohDemo.exe`. Setup keeps the default destination, skips browser bookmarks
and the Read Me, and selects restart later.

Gameplay starts the Predynastic tutorial in Nubt with the default player name,
uses the minimap to reach the road, and places three house plots. Screenshot
checks verify occupied housing, five occupants in the house details dialog and
a total population of 15. The recording returns to the main menu, confirms Quit
and dismisses both closing promotional screens before requiring normal guest
shutdown. Its coverage ends after establishing the opening settlement.

Startup uses `WHILEWAITING` to click below the main-menu buttons until the menu
is visible. This skips the opening movie and advances the title screen even
when the initial Wine startup takes longer than the first recorded input. The
retry stops before selecting Play, and the menu screenshot remains required.

Two fresh configure/install/play rounds passed locally on Win32, Win64, ST,
MT, ST JIT and MT JIT: 12 complete cases, all three phases returning 111, with
no whole-test retries. ST gameplay completed in 383 and 386 seconds after the
startup refinement; the initial unskipped-movie recording reached the local
600-second phase limit. The archive preserves the other 17 apps, their
recordings, the runner and all original demo files. It needs no engine, Wine
or filesystem changes. That addition brought the suite to 18 demo groups and
72 browser tests, with Pharaoh eligible for all three browser workers.

For local interactive recording, `SDL_RENDER_DRIVER=software` was needed to
show the native window correctly on this desktop. The accelerated host window
appeared white even though the guest screenshot showed a working installer.
This host-only recording setting is not part of the launch files. A Wine
Win16Mutex wait warning during startup also occurred in successful clean
installations; the original 16-bit setup stub was retained.


### Escape from Monkey Island demo

`monkey-island-demo-overlay.zip` contains 48 pristine installed game files and a minimal installation registry/launcher. The preparation tool used for this release pins both original installer ZIP and installed tree; it excludes the machine-specific `Install/DeIsL1.isu` uninstaller log, global Wine state, installer caches and filesystem metadata. Do not use a game directory modified during play.

The native package remains the original installer, not the overlay. The browser BAT runs `Monkey4.exe -cd` from its installed directory. A process trace of the original `MnkyDemo.exe` launcher confirmed this argument; omitting it produced a blank blue screen. Direct3D is the default, so no OpenGL override or game-specific Wine replacement is needed. Filesystem 36 is unchanged.

Overlay: 118,724,126 bytes, SHA-256 `085966301623c444a7039a0696693801edfb4e119e31d4328556a576e8686a17`. Native setup completed in a fresh prefix, and the first scene rendered with sound. ST JIT testing reached the same scene, moved Guybrush, opened a conversation and selected a dialogue line. AudioWorklet reported nonzero stereo output. This original demo has no mouse control or save/load support.


### Links 2003 demo

`links2003-demo-overlay.zip` contains 110 pristine installed game files, seven
original player/MOP files from setup, and the installation registry and launcher.
The package was built from a fresh installation and the original `MOP` and
`Players` setup directories, with installer, game and support files verified
by checksum. It excludes global Wine state, installer caches, filesystem
metadata and player-created saves. `Sergio.PIN` is installed as `Sergio Garcia.PIN`
with its original bytes. The native UI package remains the original installer,
not the installed browser overlay.

The browser launcher imports the game registry on first launch and runs
`LinksMMIII.exe`. Both browser and native recipes disable Wine's `wmvcore` for
this game. Without that setting, Wine 11.0 filesystem 36 fails during startup in
the original `WMA.dll` at offset 0x1004 after unsupported media-reader interface
requests. No game executable or shared Wine filesystem was patched.

Overlay: 176,328,407 bytes, SHA-256
`ac4c556ceb0d1995241aa6378150245f2a1399332e66b512563764f22ba2178f`.
Packaging verification reproduced the tested overlay byte for byte. Native
new-game play and ball-hit sounds were confirmed by the user. A fresh ST JIT
browser test on filesystem 36 reached the swing tutorial with spoken
instructions. Other music/commentary, online play, and all nine holes have not
been comprehensively tested. The website thumbnail shows Sergio Garcia at the
Skeleton Coast tee, captured from native Boxedwine on 2026-11-14. Jenkins, local
demos and the homepage use the same gameplay image.

#### Quick Start vertex-buffer crash (revision 43 published, 2026-11-22)

With web filesystem 42, Quick Start loads Skeleton Coast to 100%, then faults
at `0x466c4c` (`LinksMMIII.exe + 0x66c4c`). The game writes vertex colors through
a retained Lock pointer after Unlock and DrawIndexedPrimitiveVB. WineD3D's
WebGL static-buffer upload frees that unlocked buffer's CPU shadow.

The [v56 patch series](../testing/wine/webgl-test-divergences-v56.json)
keeps WebGL DirectDraw vertex buffers on the existing CPU path, so the pointer
stays valid and subsequent draws upload the changed colors. The game files,
reported vertex-buffer caps and non-WebGL routing are unchanged. The focused
probe and before/after results are documented in the
[graphics testing guide](../testing/wine/GRAPHICS_README.md#directdraw-vertex-buffer-lifetime-regression).

The initial debugging candidate was
`tmp/links2003-quickstart/TinyCore15Wine11.0-web-links-test.zip`, SHA-256
`41b7836868898b28e22326d11e8da900cd7fdaa5add4dcda2867eaa0dc3de39b`.
It differs from web filesystem 42 only in `C:/webgl/ddraw.dll` (SHA-256
`70af5190f03b0c403d67f5b4d68500e744673f93f97199c34c4bc1fa7ff298d6`).
It is retained as diagnostic evidence. Revision 43 used the clean v56 rebuild
in `tmp/filesystem-v43-release/TinyCore15Wine11.0-web.zip`, SHA-256
`f2c60ee5c547799bbcd945a39b54a9f3740ca5798d03ef0b62b2bccc13e748b6`.
Revision 43 is published and verified; its only changed runtime member is
`C:/webgl/ddraw.dll` (SHA-256
`0a2ad84282862f882161d2afa98cc94b8b9eba19aadf7197695074cdcf94e6bc`).

Serve the repository root with `node project/emscripten/server.mjs --root . --port 8036`
and open the existing ST JIT runner:

```text
http://127.0.0.1:8036/project/emscripten/Deploy/Web/SingleThreadedJit/boxedwine.html?root=TinyCore15Wine11.0-web.zip&rootBase=/tmp/filesystem-v43-release/&overlay=links2003-demo-overlay.zip&overlayBase=/project/linux/Deploy/LocalBuildSite/demos/apps/&p=c%3A%2Flinks2003-demo.bat&resolution=800x600&bpp=32&auto=true
```

For a fresh setup without changing saved data, append `&storage=memory`. Accept
the display and Create Golfer dialogs, enter `James`, click Next three times,
Finish, then No for the lesson, and choose Quick Start. With an existing saved
profile, decline resuming the previous game and choose Quick Start.

Both paths reached the Skeleton Coast hole 10 tee in ST JIT with the initial
debugging candidate. Screenshots and browser console logs are saved as
`tmp/links2003-quickstart/final-fresh-james-quickstart.{png,log}` and
`final-saved-profile-quickstart.{png,log}`. These checks cover the reported
startup crash; they do not qualify a full round or gameplay in every runtime.

Both paths also reached the tee with the final revision 43 ZIP. The fresh
`James` setup used `storage=memory`; the saved profile declined resume before
Quick Start. Screenshots and console logs are in
`tmp/filesystem-v43-release/links-fresh-james.{png,log}` and
`links-saved-profile.{png,log}`.

### Galactic Battlegrounds trial

Build 20 retried SWGB on the Mac ST browser target after a real guest crash
while returning from the achievements screen to the Vader campaign menu. Wine
reported a read fault at `08470000` in the original executable at `005E7203`.
The fresh retry passed. The faulting instruction reads the next element while
shifting an array; an out-of-bounds read is a hypothesis, not a confirmed demo
defect, because the original log lacks the fault registers and allocation bounds.
One isolated repeat with the exact CI20 runtime/assets and three further repeats
with only `WINEDEBUG=+seh` added all passed install/play without retries. This
intermittent fault remains unresolved; the recording and demo are unchanged.

Build 43 reproduced the same read address and instruction on the Mac ST browser
target at the same achievements-to-campaign transition; its fresh retry passed.
The retained failure screenshot shows Wine's crash dialog over the achievements
screen. This is a recurring guest crash, not a screenshot mismatch; the missing
fault registers and allocation bounds still prevent attributing it to the demo.

Build 53 reproduced the same read at `08470000`, instruction `005E7203`, on the
Mac ST JIT target after the achievements checkpoint. The screenshot again shows
Wine's crash dialog, and the second fresh attempt passed. The recurrence in both
ST interpreter and ST JIT modes means this is not confined to JIT execution;
fault registers and allocation bounds are still needed to identify the cause.

`automation49.zip` corrects the mission-entry checkpoint in this recording.
Jenkins build 13 on native Linux x64 entered gameplay successfully, but its
reference crop still showed the disappearing objectives dialog's Intelligence
and Reconnaissance tabs. A faster transition could miss that transient image
and time out despite a correctly loaded mission. The same crop now checks the
stable Tech Level 1 gameplay display. All input commands, later selection and
movement checks, exit checks, demo files and other reference images are unchanged.

The corrected recording passed twice with fresh roots/profiles on Win32, Win64
and all four browser targets, plus twice on native Linux x64: 14 complete cases,
28 phases and no retries. Browser runs also completed their filesystem flushes
without errors. The archive records the inputs and results in
`automation/provenance/swgb49.json` and preserves the automation48 validation as
provenance. No engine, Wine, filesystem or demo patch is involved.

`automation48.zip` includes the `swgb` automation recording using the original
73,387,227-byte `SWGB_Trial.exe` from the native demo catalogue. Its SHA-256 is
`c46e9a45f2d0c7bf75e8b3fca4fae9e54765af9cf110d7613071badc93d4d3d2`.
The installer and demo files are unchanged.

The two phases install the trial with its default components and then launch
`Game/battlegrounds_trial.exe`. Gameplay creates player `b`, selects Darth
Vader's Incursion on Yavin IV campaign on Easy, skips the briefing, checks the
mission objective, selects Vader and moves him south. The same destination is
checked first as empty and then occupied by Vader. The recording quits through
the confirmation, achievements, campaign and main menus, dismisses the trial's
closing screen, and waits for normal process exit.

Installer completion checks the launcher's static logo because its button text
changes color with focus and hover. The movement crop excludes a neighboring
unit's animation; a terrain-reveal check was insufficient because the arriving
transports reveal nearby ground too. The campaign-button recovery stops as soon
as the campaign screen matches. No pre-created player or save is packaged.

The final recording passed two fresh install/play runs on each of Win32,
Win64, ST, MT, ST JIT and MT JIT: 12 complete cases and 24 successful phases,
with retries disabled and exit code 111 throughout. The archive embeds the
source, recording and runtime hashes and per-phase results in
`automation/provenance/swgb47.json`. The full Wine 11 revision 48 filesystem
remains pinned. No Boxedwine, Wine, filesystem or other demo recording changes
were needed. Together with SimCity and SimTower, Jenkins schedules 21 demo
groups and 84 browser tests.

During local qualification, low disk space caused Chrome to forcibly close the
IndexedDB databases. The game still reached exit 111, but the runner correctly
failed the final filesystem flush with "The database connection is closing."
Temporary diagnostics recorded forced-close events without application close
calls. Chromium's
[quota defaults](https://chromium.googlesource.com/chromium/src/+/main/storage/browser/quota/quota_features.cc)
include a 2 GiB free-space reserve. Lossless NTFS compression restored space;
the final runs retained a free-space trace and passed without changing the
runner, disabling persistence checks or retrying failed cases.

`galactic-battlegrounds-trial-overlay.zip` contains all 184 pristine installed
files from the original `SWGB_Trial.exe`, including the empty `Game/SaveGame/`
directory. File hashes were checked against a snapshot taken before the first
game launch. The package adds only a BAT launcher and the game's installation
and DirectPlay registry entries. It excludes global Wine state, installer caches
and player-created profiles or saves. The native UIs use the original installer.

Overlay: 69,984,742 bytes, SHA-256
`dad7dad7edbe70b08dcaa762404e7e01b48183c8588c6e9c4e7c3648e7266a1d`.
The browser starts `c:/galactic-battlegrounds-trial.bat` at 1024x768, 32-bit, with
`registry=gdi`. That preset sets both Wine renderer keys and disables WebGL;
setting only `DirectDrawRenderer` is insufficient with Wine 11. GDI also fixes
the New Player dialog's mixed Windows controls and DirectDraw rendering.

ST JIT testing on filesystem 39 created a player, entered the Darth Vader
campaign's Incursion on Yavin IV mission, selected troops and moved them.
AudioWorklet output contained nonzero audio with no queue failures. The user
also confirmed native gameplay. Multiplayer and native macOS/Linux gameplay
are untested. The web thumbnail is the native gameplay scene selected by the
user on November 15, 2026. Jenkins, the local demo site and the homepage demo
catalogue use that image. No engine or filesystem change is required.

### The Movies: OpenGL automation qualification

Local qualification on November 29, 2026 passed playback in all four browser
targets (ST, MT, ST JIT and MT JIT) on Windows/NVIDIA, Linux x64/Intel, Linux
ARM64/Asahi and macOS/Metal: 16 successful cases, each with retries disabled.
The recording starts a fresh studio, checks a static 100x105 crop of its 3D
facade, pauses, returns to the menu and quits normally with exit code 111.
It does not test extended gameplay or sound. The original installer, installed
game files and revision 48 Wine filesystem are unchanged.

The facade needs references selected by graphics backend/GPU. All four browser
modes on a host use the same reference; Metal and Asahi WebGL also share one.
Native Windows and Linux Intel output share a separate reference. Keep the
existing image comparison tolerance: selecting the correct reference resolves
the observed rendering differences without relaxing the assertion.

The official runner selects Wine's WebGL profile, `-hideWindow`,
1024x768 at 32 bpp, `-nosound` and `-forceRelativeMouse`. Browser playback uses
`TIMEOUT=900` per command and an 1800-second outer phase limit. ST took about
19 minutes on Windows and 16 minutes on Linux ARM64. Escape recovery skips the
intro while waiting for the first menu, and stops as soon as that menu matches.
The default timeout for other recordings remains 300 seconds.

On Linux, the tested headless Chrome command needs `--enable-gpu --use-gl=angle
--use-angle=gl` plus access to the desktop's `DISPLAY` and `XAUTHORITY`.
Without that setup, Chrome selected SwiftShader and timed out during the intro.
Serialize this demo's browser targets on the 16 GB ARM worker: running four at
once exhausted memory and caused the kernel to kill a browser.

Native installer/playback passed locally on Win32 and Win64. Playback from the
original installed overlay also passed on the Windows Intel and Adreno workers
and native Linux x64 and ARM64. Native macOS ARM64 also passed in the logged-in
Jenkins account and shares the Asahi reference. The Adreno recording uses Escape recovery for
an intermittent intro timeout, retaining its existing facade reference; it
passed twice with fresh roots after that change.
Windows tests must run in an interactive desktop session; the SSH service's
session 0 did not provide usable OpenGL. A disconnected Remote Desktop session
can also lose hardware graphics access. In build 46, disconnecting the Intel
worker's RDP session before native automation left SDL using its software
renderer and Wine reporting `Failed to get any configs from eglChooseConfig`.
Broken Sword exited before its first checkpoint, while other GL demos exited
or timed out. The same Alone in the Dark recording passed after returning the
worker's existing Jenkins session to its console, with no runtime, filesystem
or reference-image change.

Both Windows automation stages run `prepare-windows-desktop.ps1` before the
tests. It leaves active console and RDP sessions alone, and uses `tscon` to
restore its own disconnected session only when no other logged-in session
occupies the console. It verifies the resulting console session and fails
before running tests if restoration is unavailable. Session 0 is rejected.
The helper's decision tests run with
`powershell -File tools/jenkins/test-prepare-windows-desktop.ps1` without
transferring any sessions.

Before leaving a Windows worker through RDP, run `query user` to identify the
session containing the Jenkins agent, then run `tscon <session-id> /dest:console`
from an elevated prompt. This transfers that session to the console and
disconnects RDP without logging off the agent. An administrator SSH connection
can perform the transfer too; keep Jenkins and its tests in the existing
desktop session. Processes that already failed graphics initialization need
to be relaunched after the transfer.

macOS must run under the logged-in desktop account: SSH as another user failed
before rendering (`CGL` invalid
display; SDL reported no displays). Access to the Jenkins desktop account
resolved that environment issue without an engine or reference-image change.

Engine fixes cover GL framebuffer capture for recording/playback, WebGL RGBA
readback, browser GL initialization, MT OffscreenCanvas, Linux window-capable
pixel formats, and orderly SDL/GL shutdown before Emscripten exits. Playback
requests individual GL readbacks instead of keeping continuous capture active.
Windows Chrome profile cleanup allows up to 30 seconds for child processes to
release cache handles; persistent cleanup failures still fail the run.

`automation51.zip` adds Movies and preserves all 21 existing demos byte-for-byte.
It embeds the unchanged `the-movies-demo-overlay.zip` as `files/game.zip` and
includes the tested scripts/images under `profiles/`. Native launchers select
`-graphics-profile native-intel`, `native-adreno`, `native-asahi` or
`native-nvidia`; a missing profile fails rather than falling back to another
GPU's reference. The Java runner mounts the installed overlay and uses a fresh
writable root for each attempt. Browser preparation expands that same original
overlay without patching it, selects the host's profile from the manifest, and
verifies the selection when reusing its cache. For a different qualified browser
GPU, set `BOXEDWINE_AUTOMATION_GRAPHICS_PROFILE` before both preparation and runs.

Source `tools/jenkins/opengl-automation-env.sh` on Linux before local tests. It
uses the existing display and authority when supplied, otherwise the desktop's
`:0`, `~/.Xauthority` or single KDE `xauth_*` file. The browser command enables
hardware ANGLE only for OpenGL apps on Linux. Store large qualification caches
on disk: Fedora's memory-backed `/tmp` also enforces a per-user quota.

The separate Linux Cinebench commands also source this helper. `-novideo`
suppresses presentation, but Wine can still query GL capabilities during
startup, which initializes SDL video. Each benchmark uses `-attempts 3`, like
the other native automations. The runner retains failed-attempt evidence and
stops after the first successful attempt. There is one Pipeline invocation;
exhausted attempts or an invalid score fail the stage.

Native Linux automation defaults SDL to the qualified X11/XWayland backend;
an explicit `SDL_VIDEODRIVER` override is preserved. Build 18's ARM Linux agent
inherited `WAYLAND_DISPLAY=wayland-0` from its desktop session. SDL failed before
Wine started with `The video driver did not add any displays`. An independent
SDL initialization probe reproduced that failure with both automatic and
explicit Wayland selection, while X11 exposed a display. Select the same backend
in Jenkins and local qualification instead of relying on their different
inherited session environments. With the helper selecting X11, the exact
packaged ARM executable passed Movies on its first attempt in 141 seconds,
including the unchanged facade reference and normal exit.

The archive records the original qualification in `provenance/movies51.json`.
Detailed local evidence is under `tmp/movies-automation/qualification/` and
`tmp/movies-automation/release51/`. The Movies change requires the matching
runtime's GL capture and `TIMEOUT` support and the current Java/browser runners.

## Six more catalog demos and F22 cursor recovery (automation52)

`automation52.zip` adds these original catalog packages to both native and
browser automation. Each recording uses the same references on all targets.

| App ID | Coverage | Display |
| --- | --- | --- |
| `spherejongg` | New game, instructions, statistics prompt, new-game controls and end card; the randomized board is excluded | 800x600, 32 bpp |
| `winroids` | Start a game, pause, check the player and menu, then quit | 800x600, 32 bpp |
| `wintrek` | Start a mission, check the bridge controls, then handle either alert-dependent exit dialog | 800x600, 32 bpp |
| `netsurf` | Original silent installer, two offline HTML pages, relative-link navigation and close | 800x600, 32 bpp |
| `norse` | Main menu, first-level HUD, movement and window close | 800x600, 16 bpp |
| `nitemare` | Original installer, color warning, menus, first-level HUD, movement, exit confirmation and declining the order-form prompt | 800x600, 32 bpp |

All six passed Win32, Win64 and ST/MT/JIT/MTJIT locally with fresh roots and no
retries in final qualification. Native Jenkins also runs them on Linux x64,
Linux ARM64, macOS ARM64 and Windows ARM64. NetSurf's two HTML fixtures are
additional test data; original demo files are unchanged. WinTrek's random
mission can be in green or red alert, which changes its exit dialog; the
recording handles both without assuming a particular mission. Nitemare still
has corrupted title/toolbars in 8-bit mode, so its recording acknowledges the
application's color warning and uses its working 32-bit mode. This is not a
confirmed demo defect. Norse requires 8- or 16-bit color; 16-bit playback passes.

F22's ARM Linux retry in build 20 differed from its post-flight briefing
reference only at 273 software-cursor pixels. Its `screenshot5.bmp` now checks
the original upper 605x410 crop, excluding the cursor at the Accept button.
Every retained pixel matches the failed screenshot exactly. The correction
passed all six local targets and two fresh install/play runs on the ARM worker.
Its other recordings and all other existing apps are preserved byte-for-byte.

The matching runtime also implements X11 image raster operations at every
supported bit depth, including AND/XOR uploads used by paletted Wine drawing,
plane masks, GC clipping and unaligned monochrome images. The regression fails
on the previous runtime and passes with the fix; all 902 native unit tests pass.
This fixes the ignored operations, but does not resolve Nitemare's separate
8-bit display corruption. Qualification and original-input hashes are embedded
in `automation/provenance/catalog52.json`; the full Wine filesystem pin is unchanged.


## RollerCoaster Tycoon and Tropico (automation53)

`automation53.zip` adds `rct1` and `tropico` to both runners, bringing the app
suite to 30 demos and 120 browser cases. The native suite also retains its
separate Cinebench benchmark. All existing archive entries are preserved.

RollerCoaster Tycoon installs the original `rct-edl.exe`, opens the Forest
Frontiers scenario, checks its objective and closed-park status, opens the
park, verifies the changed status, and exits through its menu.

Tropico installs the original demo, starts its tutorial, and checks the zoom,
zoom-out, rotation and time lessons before returning to the menu and exiting.
The demo automatically chooses graphics settings from machine speed. Initial
browser MT testing selected 800x600 with lower detail; ST timed out while
loading the tutorial. The final recording uses a 1024x768 desktop and an
unchanged settings file generated by the game during native playback.
`Install2.txt` copies that file to `data2/TROPICO.CFG` through Wine's `cmd.exe`.
This is a normal game configuration; no demo executables or DLLs are patched.
The preset SHA-256 is
`87369c5a639fdd65902de22bffd8af8bb7e8f0ab7376fb87b7f1ae105913f0ed`.

Both final recordings passed Win32, Win64, ST, MT, JIT and MTJIT locally on
their first attempts: 12 cases and 30 installer/configuration/playback phases.
Browser results include successful filesystem flushes. Reference images are
shared across these targets. Other native workers are validated by Jenkins.
The archive includes original-package hashes, settings provenance and the
qualification results in `automation/provenance/catalog53.json`. The Wine
filesystem remains version 48.

## Guest memory in browser GL dispatch

When an MT browser GL call must run on the UI thread, its callback now selects
the calling guest thread for the duration of the call. Pixel and array
marshaling can materialize guest pages, and those paths use the current guest
thread's memory. Settlers IV exposed the missing selection in
`glTexSubImage2D`: the callback reached `RWPage::internalGetRamPtr` with the
wrong thread, then trapped in `pthread_mutex_lock` with an unaligned address.
The original installed demo passes its tutorial and exits normally after the
fix, on both MT and MTJIT.

An app setting of `"webgl_thread_canvas": false` selects a shared UI-owned
browser GL context. The runner passes this through the shell's `em-env` URL
parameter on every phase, including retries; a Wine `-env` argument does not
set the Emscripten host environment. Settlers IV currently requires this
setting: worker-owned canvases stall before its first intro. With the shared
context and corrected guest-thread selection, its original installer and
playback pass all four browser targets without retries. Other apps retain
the default context mode.

An app setting of `"higher_renderer_memory_limit": true` opts Linux Chromium
into its `HigherRendererMemoryLimit` feature. Large installer-to-game handoffs
can exceed Chromium's renderer data limit even when the guest WebAssembly heap
has room. The setting applies when the browser starts, including each fresh
retry, because all phases share that browser. Windows and macOS ignore it.
The browser sandbox and the normal phase-navigation flow remain enabled.

## World of Goo, Diablo II and Settlers IV (automation54)

`automation54.zip` adds these three original catalog demos, bringing the suite
to 33 apps and 132 browser cases. Native Jenkins runs 204 cases across its six
platforms, including the separate Cinebench benchmark. All three use
`graphics=opengl`; Settlers IV also selects the shared browser context described
above. Native recordings passed on every worker using the same reference pixels.

World of Goo installs the original demo, creates a player, opens the first
chapter and level, drags a goo ball, returns through the menus, and exits.
Hover waits and 300 ms presses let the game's button feedback settle. Its
browser run requires the hidden-helper-window and aliased-context shutdown
fixes described in the graphics testing guide.

Diablo II installs the original demo, runs its video test and chooses DirectDraw,
creates a character, enters the game, opens the inventory, moves the equipped
weapon into the backpack, and saves/exits. Its installer path check excludes
the list of drive letters, which differs between native and browser prefixes.
The retained title/prompt pixels match the earlier failed browser captures
exactly. Gameplay uses the worker-canvas resize fix when changing resolution.

Settlers IV installs the original demo, declines the optional software, starts
the tutorial, checks its first two lessons, ends the game, and exits. Its slow
installer checkpoint allows 600 seconds; the remaining checkpoints retain the
300-second limit. The browser uses the original installer, not an installed
replacement package.

RCT1's Mac MT retry in build 22 reached the completed installer, but its
self-extractor remained above the middle of the completion reference. Clicking
the completion title activated the window without removing that obstruction;
clicking Cancel was also ineffective. The final check uses the original
Uninstall/Exit-button crop at `(362,414)`, size `282x22`. Every retained pixel
matches both failed screenshots exactly. The recording still closes the
completed installer with Exit and requires normal shutdown. No recovery clicks
are included. Both native Windows targets, all four browser targets, and three
fresh Mac MT install/play runs passed on their first attempts.

The release contains 24 passing local cases for these four recordings, plus
six native worker runs for each new demo and the three Mac RCT1 repeats. Its
provenance is `automation/provenance/catalog54.json`. Every automation53 entry
is preserved byte-for-byte except RCT1's installer script and cropped reference.
Original demo executables and DLLs are unchanged; the Wine filesystem stays at
version 48.

Build 22 completed all 186 native and 120 browser cases from automation53.
Besides the corrected RCT1 retry, native Win64 retried F16 once with the known
`0x00567e06` mixer NULL read. Cinebench also retried once: its report identifies
an access violation at `0x005c29a3` in `RayMPThread` while rendering `cpu.c4d`.
The later `0x4603873a` exception is not the original reported fault. The
Cinebench cause remains under investigation; a crash in the demo's address
range alone does not establish a demo defect.

## Half-Life Uplink and MDK Performance (automation55)

`automation55.zip` adds `halflife` and `mdkperformance`, bringing the suite to
35 apps, 140 browser cases, and 216 native cases including Cinebench. Its size
is 1,482,176,196 bytes and SHA-256 is
`de632be59298cd58a92a84844df2e03691b8cf16c5fc946c156f8d0fa97c4fbd`.
The Wine filesystem remains at revision 48. Every prior archive entry is
preserved byte-for-byte; neither demo's executable or installer was modified.

Half-Life performs a fresh installation, starts a new Easy game using the
original software renderer, checks the in-game health display, then exits
through the menus. The recording disables sound and the startup logo. Native
OpenGL showed incorrect geometry, and the browser GL path reported unsupported
`glAlphaFunc`; these paths are not qualified by this software-renderer test.

MDK uses `-ddrawOverride /files` and a supplied `ddraw.ini` selecting GDI with
uncapped timing. It checks the benchmark title and reference labels, renders
for five more seconds, and exits normally. The changing performance score and
animation pixels are not compared. It requires engine commit `de4f96a37`, which
applies CNC-DDraw overrides in Emscripten and preserves the app's existing INI.
All four browser targets failed before that fix and passed first attempt after
it; Win32/x64 checks also demonstrated that the custom INI is preserved.

Both demos passed Win32/x64 locally, all four browser targets, and all six
native Jenkins worker configurations on their first attempts: 24 cases and
36 phases. MDK's physical-worker checks used the existing native override path;
its two local native checks and four browser checks also cover the new engine.
The archive includes input hashes and qualification records in
`automation/provenance/catalog55.json`.

Build 23's only browser failure was the old RCT1 MT installer completion image.
All three failures exactly match the unobstructed crop already in automation54;
three fresh Linux MT repeats with that recording passed both phases first try.
Native Win64 SimCity retried after an unknown exception during exit. Four fresh
local x64 runs with Wine exception tracing passed; the cause remains unresolved.
Four local Cinebench CPU-scene replays also passed without reproducing build
22's fault. Neither failure has been classified as a demo defect.

## Jenkins build 25: native window wake-ups and ARM memory ordering

Build 25 passed all 140 browser cases on their first attempts. Native coverage
was 215/216 cases: Windows ARM64 World of Goo failed nine play attempts before
its first image checkpoint. WineD3D reported an invalid command opcode, followed
by a guest fault at `0x004e1330` or a blocked graphics worker. These are execution
failures, not reference-image differences. The original demo and filesystem 48
were retained throughout diagnosis.

Linux x64 Settlers IV also retried after `BadWindow` in `X_SendEvent`. GDB
reproduced the same failure in World of Goo and identified SDL 2's event
wake-up. SDL sends that request on a separate X connection; even serializing
`SDL_PushEvent` with window destruction does not guarantee that the server
receives the wake-up first. The error can invoke process exit on a guest thread
while the UI thread waits for SDL's wake-up mutex, preventing recorder timeout
cleanup too. Commit `6bafd82e5` uses `SDL_PollEvent` with a 1 ms sleep for Linux
X11 waits, avoiding the transient native wake-up window. Three fresh pairs of
Settlers IV and World of Goo passed all 12 install/play phases on their first
attempts with no traced X11 errors.

The ARM comparison used the same executable with normal memory ordering and
with full barriers: normal ordering reproduced the command corruption, while
the full-barrier run passed. The narrower correction retains acquire/release
ordering when an instruction reaches the checked memory tier: ordinary
`LDR`/`STR` replacements for `LDAPR`/`STLUR` need a barrier after a load and
before a store. Two fresh World of Goo recordings passed with the diagnostic
version of this correction. The production build then passed two more fresh
install/play runs on their first attempts, in 266 and 329 seconds, and all 897
native ARM unit tests. A separate Wine-style queue stress probe passed both
before and after the correction; it did not reproduce the game failure.

Disabling Wine's graphics worker (`csmt=0`) also avoided command corruption,
but its recording missed the name dialog's OK click and timed out. It is not
used as an automation workaround. No game files, recordings, reference images,
automation archive, or Wine filesystem were changed for these engine fixes.

## F22 pre-mission recovery (automation56)

The F22 recording clicked Quick Mission once, but its recovery while waiting for
the next screen clicked only the subsequent confirmation button. A deliberately
missed initial click reproduced the timeout on Win32 after the first two image
checks. `automation56.zip` repeats Quick Mission and that confirmation click
every five seconds until the existing mission checkpoint matches. This changes
one recording command; all eight gameplay checkpoints, reference images, demo
files, and other archive entries remain unchanged. The Wine filesystem stays at
version 48, and the suite remains 35 apps and 140 browser cases.

Fresh install/play runs passed first attempt on Win32, x64 and all four browser
targets. The deliberately missed-click variant also passed on those six
targets, exercising the recovery without changing the packaged recording's
initial click. The physical Windows ARM64 worker passed a fresh install/play
with the same executable used by Jenkins build 27. The archive includes the
validation details in `automation/provenance/f22-56.json`.

This does not establish a fix for every F22 retry. Build 27's Windows ARM64
attempt remained on the pre-mission menu, but its final cursor position differs
from the forced missed-click reproduction. Win32 matched all eight images and
then failed to exit despite repeated clicks. A separate local run stopped on a
black screen after returning from flight. Four Win32 and two Windows ARM64 runs
with bounded timeout stack diagnostics passed without reproducing those stalls.
Keep the original demo and retain failure artifacts; these remain unresolved
compatibility or input issues, not demonstrated demo defects.

Three initial local browser runs completed their gameplay checks but failed
when Windows retained Chrome profile file locks beyond the runner's 30-second
cleanup deadline. All four forced-click runs and four subsequent normal runs
completed with successful cleanup. No cleanup timeout or failure check was
relaxed, and this intermittent host cleanup issue remains unclassified.

Build 27 also reproduced F16's known `0x00567e06` mixer fault on Win64. An
isolated host-priority experiment introduced a Loading-screen stall; combining
it with blocking short sleeps passed, but ordinary control runs passed too.
Those experiments do not establish a mixer fix and are not part of the runtime
or this archive.

## Links 2003 (automation57)

`automation57.zip` adds the original Links 2003 demo installer and an OpenGL
recording with 21 gameplay checkpoints. It creates a player, opens Quick Start,
changes the course view and aim, ends the round and quits. A repeated aim click
recovers a missed initial press while retaining the same reference image. The
native graphics profiles use the same cropped references as the browser run.
No demo binaries are modified. All 9,661 previous app and benchmark entries are
preserved byte-for-byte, including automation56's F22 recovery.

Native and browser automation now use the full Wine filesystem revision 49.
Regular Wine's D3D7 vertex-buffer upload could evict the CPU allocation that
Links retains after Unlock, causing a native course-loading fault. Revision 49
uses the existing CPU vertex-buffer path, preserving the pointer and uploading
current vertex data on each draw. The separate WebGL DLLs already had this fix
and are unchanged. See the
[graphics regression notes](../testing/wine/GRAPHICS_README.md) for the lifetime
probe, before/after DirectDraw groups and host Windows comparison limitation.

Fresh installation and gameplay passed on Win32 with the final full ZIP, x64
with the final web ZIP, and the physical Linux x64 worker with the final full
ZIP. The Mac passed with a prototype containing the identical rebuilt DirectDraw
module. All four browser targets passed on their first attempts with the final
full ZIP, checking all 21 gameplay images and completing profile cleanup. The
ST run exercised the repeated aim click. An earlier MT run completed gameplay
but failed Windows Chrome profile cleanup; no cleanup policy was relaxed and
that intermittent host issue remains unresolved.

The archive is 1,652,925,958 bytes with SHA-256
`1d3c9f5d966209746e284d21a35dd13eb96e50957171213518428cd90455f190`.
The hosted archive was downloaded in full and verified before changing the
consumer pins. It contains qualification records under
`automation/provenance/links2003-57.json`. The suite now has 36 apps, 144 browser
cases and 222 native cases including Cinebench. Build 29 subsequently passed
all 222 native cases on their first attempts, including Links on all six native
configurations. Links also passed all four browser targets on the Mac. The
complete browser matrix finished 143/144; Diablo II JIT failed under the ARM
memory pressure described below. F16 MTJIT retried its known mixer fault once.

## Diablo II browser memory on ARM Linux

Build 29 exhausted the ARM Linux worker's 16 GB of RAM and 8 GB of swap while
running Diablo II's four browser targets together. The kernel killed Chromium
renderers, and the runner reported `renderer_terminated` during installation.
The worker also became slow to accept SSH connections. Repeated fresh browser
attempts did not remove the concurrent memory pressure.

Diablo II therefore uses `sequential_labels: ["linuxArm64"]`, as Daytona does.
All four targets remain enabled and share one worker allocation; only ARM Linux
runs them one at a time. Linux x64 and Mac retain parallel execution. No demo,
recording, runtime or filesystem bytes change. The Python runner checks and the
five mocked Jenkins pipeline scenarios pass. The sequential ARM browser replay
and the next complete Jenkins build still need to confirm the change.

## Alice: native-only automation

OpenGL-only games are qualified for native automation, without pursuing
Emscripten support. Games with DirectDraw/Direct3D or software renderers remain
browser candidates. An automation `graphics=opengl` setting selects the host
backend and does not, by itself, mean the game is OpenGL-only; Wine can translate
a game's Direct3D rendering through that backend. Thief is one such candidate.

`automation58.zip` adds the original Alice catalog demo to the native suite.
Alice is deliberately absent from `emscripten-automation.json`'s app list.
The shared archive has 37 native apps plus Cinebench, giving 228 cases across
the six native configurations; the browser suite remains 36 apps and 144 cases.

The setup phase runs Wine's `reg.exe` to set
`HKCU\Software\Wine\X11 Driver\UseEGL` to `N`, matching the catalog's existing
`UseEGL=false` setting. This must be applied to the writable prefix: native ZIP
mounts give the first ZIP precedence, so adding a registry to an app overlay
after the Wine filesystem does not override its registry. No runner, Wine,
filesystem or game binary change is needed.

The recording starts a new Easy game, lets the introductory sequence finish,
checks a rendered part of the game world, opens the pause and quit menus, and
exits normally. It checks five images. The NVIDIA, Intel, Asahi and Adreno
profiles all use the same reference images; the original 29 demo files are
unchanged. Playback took roughly 4.6 to 10.9 minutes on the qualified workers,
so the recording retains a 600-second timeout for each checkpoint.

Fresh setup and playback passed on their first attempts on native Win32,
Win64, Windows ARM64, Linux x64, Linux ARM64 and macOS ARM64, plus local NVIDIA
Win32 and x64 builds: eight cases and sixteen phases. These results qualify
desktop OpenGL only. Alice's browser work was stopped at the user's request;
no WebGL support is claimed or enabled.

The archive is 1,736,723,835 bytes with SHA-256
`bec04eb2ad5a83bcf20442f62e0f373e2cc8625bd4d29f36fcd97a6fae43053b`.
It preserves all 9,795 existing app and benchmark files byte-for-byte, retains
Wine filesystem 49, and includes the native qualification records in
`automation/provenance/alice-58.json`. Monkey Island and Thief are still private
candidates and are not included in this release. Full Jenkins qualification
of the expanded native suite follows publication.

### Alice's Intel world checks: automation60

Build 31 reached the correct game world on Linux x64 but exhausted all nine
attempts comparing `world.png`. The final frames differed in small texture
regions. Replacing the reference with an Intel frame did not consistently match
the other captured Intel frames at the recorder's existing tolerance.

`automation60.zip` changes only the `native-intel` world assertion to two crops
of the original reference: 236x63 at (109,26) and 124x82 at (256,90). They retain
25,036 pixels of the rendered scene, exclude the observed unstable regions,
match all nine failed Linux captures and reject blank and wrong-scene controls.
The comparison tolerance and the menu, difficulty, pause and quit checks remain
unchanged. Three fresh Linux x64 runs and fresh Intel Win32/Win64 runs passed
with retries disabled; playback took 266â€“276 seconds.

The archive preserves the other 10,016 app/benchmark files, all game media,
the native runner, the other Alice profiles and filesystem 49. The two Windows
ARM64 retries in build 31 showed a different camera view and remain under
investigation. Alice remains native-only. The shared archive contains 38 native
apps plus Cinebench; 37 apps are browser-enabled.

Build 31 also exposed the browser preparer's assumption that every archived app
was browser-enabled. The explicit `native_only_apps` inventory fixes this while
retaining exact archive validation. The regression reproduces the original
failure; all 21 Python checks, five pipeline scenarios and preparation/reuse of
all 37 browser overlays from the complete published archive pass.

## Recorder clipping at the desktop edges

The private Monkey Island candidate exposed a host access violation on Windows
ARM64 during normal exit. Its 640x480 window moved to (-1,-1) on an 800x600
desktop. The recorder skipped the hidden source column but still copied 640
pixels per row. The crash dump and matching symbols showed the final copy
reading four bytes beyond the window's allocation in `putBitsOnWnd`.

Recorder copies now reduce the visible width when clipping the left edge,
apply the right limit to the clipped destination, and skip empty rectangles.
They copy pixel bytes without row padding; rounding a clipped 16-bit row up to
four bytes could also read and paint one extra pixel. Row strides retain their
normal alignment. Version-2 playback retains its historical top-edge source
row convention.

`Test recorder window clipping` exercises partially and completely off-screen
windows, windows spanning both edges, 16/32-bit pixels and recording versions
2/3. Its padded source makes an overread observable as an incorrect pixel.
The original code fails the test; reducing the width alone still fails the
16-bit cases; the complete correction passes. This test requires a test build
with both the recorder and local-server support enabled. On MSVC, use the
`Test` configuration with `BoxedwineAutomation=true` and compile with
`CL=/DBOXEDWINE_RECORDER` (rebuild when changing that environment option).

With the complete correction, three fresh Windows ARM64 setup/playback pairs
passed without retries using the normal Release configuration and the original
Monkey Island files, recording and images. Playback took 176â€“179 seconds and
exited normally each time. Local Win32 also passed fresh setup and playback;
x64 had already passed the width correction before the additional 16-bit fix.
All four browser targets compile with the complete correction. No Wine or
filesystem update is involved.

## Monkey Island and Contraptions recovery: automation59

`automation59.zip` adds Escape from Monkey Island to native automation and all
four browser targets. The suite now contains 38 native apps plus Cinebench
(234 cases across six native configurations), and 37 browser apps (148 cases).
Alice remains native-only. Thief remains a private candidate.

Monkey Island installs from the original installer media. Its 61 files were
extracted from the original self-extractor's ZIP streams and verified
byte-for-byte; the original launcher and README are retained. The self-extractor
remains in the source download and private backup. Running the original
`INSTALL/setup.exe` directly avoids the self-extractor's severe slowdown.
Playback starts `Monkey4.exe -cd`, checks interaction and dialogue, opens the
pause and quit menus, and exits normally. Five image assertions cover that
sequence. The OpenGL automation setting selects the host graphics backend;
the demo files are unchanged.

The browser installer allows 1,800 seconds at the file-copy checkpoint, then
restores the 600-second checkpoint limit. The interpreter had reached only 59%
of the copy at the former timeout and was still progressing. All four browser
targets passed the final recording on their first attempts, including a
796-second interpreter installation. The six physical native configurations
passed their unchanged native profiles. Windows ARM passed three fresh
setup/playback pairs after the recorder clipping fix; local Win32 also passed
with that correction. The archive requires that engine fix and retains Wine
filesystem revision 49.

Contraptions now checks its existing cheese-placement image immediately after
placing the cheese, before selecting the cat. If the check does not match,
recovery clicks cycle through the inventory, cheese destination and an inert
border location. Recovery stops as soon as the image matches. The 100 ms press
duration, all reference images and original media remain unchanged. Build 30's
Mac failure showed cheese at the cat's destination; an earlier missed pickup
or placement is the likely explanation, but the image cannot identify which
click was missed.

Both normal playback and a control that deliberately omits the initial pickup
passed on local Win32/x64, the affected Mac worker, and all four browser
targets. The controls verified the recovery clicks and are excluded from the
archive. No retry was needed in these qualification runs.

The archive is 1,859,657,422 bytes, SHA-256
`f0b1e2a50a874867326eac4e6cd34d501326a74643afb9ac543543c35097c54a`.
It preserves all 9,861 other existing app and benchmark files byte-for-byte.
Original-media hashes, tested inputs and qualification results are embedded in
`automation/provenance/catalog59.json`. The full expanded Jenkins matrix is
qualified after publication; local results do not establish its outcome.

## Windows OpenGL backing-buffer lifetime

The private Thief recording exposed an invalid WGL backing DC after the menu's
rendering thread exited and a different thread started gameplay. On Windows
ARM, the same cached handle changed from pixel format 37 to an invalid format;
binding it failed, Wine could not create its DirectDraw swapchain, and the
demo subsequently faulted at `00542F38`. Reacquiring the DC from the old pbuffer
also failed with an invalid-window error.

Pbuffer creation, DC acquisition, release and destruction now run synchronously
on the persistent SDL UI thread. Binding and rendering remain on the guest's
GL thread. The dispatcher uses the SDL event path directly so shutdown does
not depend on an already-destroyed screen object. Allocation errors are saved
on the thread that reported them before cleanup can overwrite them.

The regression draws green pixels on a worker thread, exits that thread, then
rebinds and reads the original pixels. The unchanged engine fails this check
on both Intel Windows and Windows ARM; the correction passes both single- and
double-buffer cases on those workers and local NVIDIA Win32/x64. The test uses
explicit RGBA8/depth24 attributes: Intel's minimal default SDL format also
fails double-buffered pbuffer binding with the unchanged engine.

Run the focused check with
`tools/testing/test_windows_opengl_fullscreen.ps1 -PbufferLifetimeOnly` (select
`-Platform Win32` or `ARM64` as appropriate). The complete suite passes locally
on NVIDIA Win32/x64. Its existing threaded fullscreen checks still fail on
Intel and ARM with both the baseline and correction: Intel reports a GL error,
and ARM reads black at the expected green host pixel. These separate failures
are retained for investigation, not counted as passing qualification.

A normal Windows ARM Release build with the UI-owned backing buffer completed
fresh Thief setup and playback without a retry (18.7 and 179.3 seconds), using
the original demo and unchanged references. Thief is still excluded from the
published archive: a separate intermittent Win32 pause failure now reproduces
with a Wine critical-section wait and remains under investigation. No Wine
filesystem or demo file changes are part of the lifetime correction.


### Thief, Broken Sword, and Alice ARM: automation61

The archive adds Thief and Broken Sword to all six native configurations and all
four browser targets. It contains 40 native apps plus Cinebench (246 cases),
and 39 browser apps (156 cases). Alice remains native-only; OpenGL-only games
are not candidates for browser qualification. Thief supports Direct3D/software
rendering. Broken Sword uses DirectDraw; its `graphics=opengl` setting selects
Boxedwine/Wine's backend, not an OpenGL-only game renderer.

Thief's recording checks the main menu, difficulty, training briefing, gameplay
HUD, movement, pause menu, return to the main menu, and natural exit. Its original
`+sfx_no_asynch +sfx_no_asynch_all` options disable asynchronous sound. A baseline
Win32 dump showed Wine thread `0024` waiting for a critical section held by thread
`0124`, while `0124` waited for the game allocator owned by `0024`. The allocator's
recursion counter was `ffffffff`; the underlying cause has not been established.
The live game flags changed from 1/1 to 0/0 with these supported options. No game
file was edited. The Windows pbuffer lifetime correction described above is
also required. Browser MT/MTJIT use `webgl_thread_canvas=false`.

All six native configurations and all four browser targets passed without
retries. Four additional browser controls omitted the initial Escape and
verified that the pause recovery actually ran. The current Win32 engine at
`bc9cfa643` passed 24 fresh runs, in groups of three concurrent cases. An older
runtime without the final pbuffer correction passed 10/12 with the same options;
two cases stalled at the loading screen. One captured dump showed the main
thread pumping loading-progress messages, with no allocator lock cycle. Those
older stalls remain unexplained; the 24 passing current-engine runs do not prove
their cause or guarantee they cannot recur.

Broken Sword checks the opening street scene, the control panel, and the quit
confirmation before natural exit. Space recovery waits for the opening scene.
The exact existing catalog 11+ payload is preserved, including its September 2026
WINSWORD quit fix, original `.BAK`, and patch notes. This task adds no demo patch.
All 554 catalog files are byte-identical. Local NVIDIA Win32/x64, six physical
native configurations, and all four browser targets passed on their first
attempt with the same reference pixels.

Alice's Adreno world checkpoint now allows 900 seconds instead of 600, then
restores 600 for subsequent checks. Images, launch options, and all other native
profiles are unchanged, including automation60's Intel crops. Three fresh ARM
Windows runs matched every original checkpoint without retries: playback took
725.59, 723.77, and 835.45 seconds. The third ran while Jenkins was also using the
worker. This supports allowing more time for the transition; its exact timing
cause is not established. The production runner's 1800-second phase limit still
bounds the full playback. Jenkins 33's old 600-second ARM checkpoint timed out
after matching the menu and difficulty. Its Win32 F16 retry was the previously
observed mixer NULL read at `00567E06`, not an image mismatch.

No Wine filesystem change is needed; revision 49 remains pinned. Every existing
app and benchmark member is preserved except Alice's Adreno playback script.
Qualification and original-media hashes are embedded in
`automation/provenance/catalog61.json`.

Archive: `automation61.zip`, 2,027,640,871 bytes, SHA-256
`9a578ab918d2c26e5f1a2d6c04ddf0f50b83c73cc80b4c8ba1951896b6ac64e4`.

### Broken Sword and Deadlock retry fixes: automation62

Jenkins 34 exposed three significant pixel differences at the right edge of
Broken Sword's Adreno street checkpoint. Its crop is now 230 by 188 instead of
245 by 188; the retained pixels are unchanged. The compiled recorder matcher
reports three differences before the crop and zero afterward on the captured
failure. A fresh crop-only test then stayed on the street after missing Escape.
All five playback scripts now retry Escape every five seconds while waiting
for the control panel, and stop the recovery once that checkpoint matches.

The final Broken Sword recording passed three fresh Windows ARM runs, the other
five physical native configurations, local NVIDIA Win32/x64, and all four
browser targets without retries. The Windows ARM playback times were 107.16,
111.48, and 108.01 seconds.

Deadlock's ARM Linux retry was blocked by a "Message from the Human" diplomacy
dialog. Its File-menu checkpoint now retries the dialog's OK button followed by
the File menu every five seconds. Reference images are unchanged. Fresh native
Linux x64/ARM and local Windows Win32/x64 runs passed, as did all four browser
targets, without retries. A separate diagnostic added a wait and a checkpoint
for the random diplomacy message; the message did not appear and that diagnostic
timed out. It is neither shipped nor counted as proof that the recovery ran.

The archive changes only the six Broken Sword recording files and Deadlock's
playback script. All other 10,668 app and benchmark members are byte-identical
to automation61. Original demo files, Wine filesystem revision 49, and the
inventory of 246 native and 156 browser cases are unchanged. Alice remains
native-only. Evidence is embedded in `automation/provenance/retry62.json`.

Jenkins 34 also retried F16 after the known mixer NULL read at `00567E06`, and
F22 after a black frame following its flight. These issues remain unresolved;
this release does not claim to fix them. System Shock 2 remains a private
candidate while its Intel Win32 loading behavior is investigated.

Archive: `automation62.zip`, 2,027,660,837 bytes, SHA-256
`a632b8c2dbe6b95db01e14a62f1b5b34f8bee8e59676ef867ebaeca132d48c0e`.

### Monkey Island browser memory on ARM Linux

Build 35 ran Monkey Island's four browser targets together on the ARM Linux
worker. All four first installation attempts exceeded 900 seconds. During the
second attempts, the host exhausted its 16 GB of RAM and 8 GB of swap; kernel
logs record Chromium OOM kills at 01:17:40 and 01:18:54 on December 1. SSH
authentication also stalled. MTJIT reported `renderer_terminated`; JIT's next
play phase timed out. All four eventually passed after other attempts stopped.

Monkey Island now uses `sequential_labels: ["linuxArm64"]`, like Daytona and
Diablo II. Jenkins retains one worker allocation for the demo and runs its four
targets one at a time on ARM Linux. Linux x64 and Mac retain parallel execution.
The demo, recordings, Wine filesystem, runtime, and retry limits are unchanged.
The 21 runner tests and five mocked pipeline scenarios pass. A fresh sequential
ARM replay with the exact build-35 runtime and assets retained at least 4.16 GiB
of available RAM. ST, JIT, and MTJIT each passed installation and playback on
their first attempt, with no renderer termination or memory-guard abort.

MT exposed a separate installer lock wait: Wine thread `00ec` repeatedly waited
for `Win16Mutex` at `10F0E520`, owned by thread `0140`, before the first installer
checkpoint. The recording timed out after 605.78 seconds with memory available.
This is not established to be a demo defect. Serial scheduling addresses the
observed host memory pressure; it does not fix or suppress this Wine lock wait.

### System Shock 2 and Tomb Raider III: automation63

Both demos retain their complete original installer payloads: 61 System Shock 2
files and 14 Tomb Raider III files. Each recording checks installation, launches
the installed game, reaches a 3D scene, and exits through the guest. Each passed
on the first attempt on all six physical native configurations, local NVIDIA
Win32/x64, and all four browser targets. The browser runs use WineD3D with
`webgl_thread_canvas: false`. Alice remains native-only.

System Shock 2's installer requires Windows 98 compatibility, but playback needs
Windows XP compatibility: Wine's Windows 98 self-`SuspendThread` behavior prevents
the game's resource-queue handshake. An independent handshake probe reproduces
the failure in Windows 98 mode and passes in XP mode. The installer phase uses
`cmd /c start /wait setup.exe && winecfg /v winxp`, so the version changes only
after the original installer finishes.

System Shock 2 also has an audio-mixer lock cycle. The captured main thread waits
for the mixer, while the mixer waits for an allocator owned by the main thread
with recursion count `ffffffff`. The origin of that counter value remains
unresolved. The original game options `+sfx_no_asynch +sfx_no_asynch_all` alone
did not prevent it. Adding the original `+sfx_mixer_timeout -1` option prevents
creation of the mixer worker; this was verified in the running game's memory.
Six additional fresh local runs, an extra local x64 run, and two additional
physical Intel Win32 runs passed without retries. No CPU affinity is forced.

Tomb Raider III checks its main menu, New Game selection, Controls, inventory,
and paused 3D scene before a normal Alt+F4 exit. The passport animation needs a
seven-second wait. Retrying Enter while waiting for Controls dismissed that
overlay on slower targets, so the final recording sends that Enter only once.

The final ARM Linux qualifications ran after Jenkins 35 finished and passed all
three phases on their first attempt: 183.11 seconds for System Shock 2 and
140.09 seconds for Tomb Raider III. All 10,675 existing app and benchmark
members are byte-identical to automation62. No emulator, Wine, demo executable,
or filesystem patch is included; filesystem revision 49 remains pinned.
Qualification and original-media hashes are embedded in
`automation/provenance/catalog63.json`.

The suite now contains 42 native apps plus Cinebench (258 native cases) and
41 browser apps (164 browser cases). Archive: `automation63.zip`,
2,112,417,204 bytes, SHA-256
`77c9713fbfa7ad5f21c7f3e1e12f254e7392fffbb76e61ba9a7f0535efc2affe`.

Jenkins 35 completed successfully with all 246 native cases on their first
attempt, all 156 browser cases passing, and all 32 JIT unit-test batches passing.
Its F16 MT Linux x64 retry was the known mixer NULL read at `00567E06`.
SimCity's MT Linux x64 retry matched every checkpoint, including exit
confirmation, then displayed an "Exception Encountered" / "??? Unknown
Exception" dialog while exiting. That exit exception remains unresolved;
automation63 does not change or dismiss it.
Six fresh MT runs on the same Linux x64 worker with the exact build-35 browser
runtime and harness, original recordings, and `WINEDEBUG=+seh` all passed on
their first attempt (124.08 to 124.95 seconds). Those diagnostic runs did not
reproduce the exit exception and do not establish a fix.

### Additional catalog demos and Tomb Raider readiness: automation64

This release adds MechWarrior 3, Steel Soldiers, and Max Payne to native and
browser automation, and Alone in the Dark to native automation only. Alice and
Alone are excluded from the browser manifest because these original demos use
OpenGL directly. The other three demos use Direct3D through WineD3D in the
browser, with `webgl_thread_canvas: false`.

All original demo payloads are retained: Alone's 1,519 files, MechWarrior's
original self-extracting installer, Steel Soldiers' ten installer files, and
Max Payne's 75 supplied archive members. No demo executable, emulator, Wine,
or filesystem change is included. Filesystem revision 49 remains pinned.

MechWarrior uses Windows 98 compatibility and verifies the graphics device,
mission preparation, cockpit, pause menu, and mission results before leaving
through the game's promotional screen. Windows ARM uses longer mouse presses
and conditional menu recovery. Back and Accept recovery wait for their final
menu, because repeating those buttons can pass through an intermediate menu.
Options and enemy selection remain checked elsewhere in the flow.

Steel Soldiers checks mission selection, its HUD, a paused 3D building, and
normal exit. Its settings helper requires MFC42.DLL, which is absent from the
current filesystem; the original game runs using its defaults. References
account for the observed Intel, Adreno, Asahi, and Metal rendering differences.
The Mac worker requests `native-metal,native-asahi`: the runner selects the
first profile directory present, and requires every phase in that profile.
Existing apps retain their qualified Asahi recordings. Unit tests and a fresh
Tomb Raider run exercise this fallback, while Steel Soldiers uses Metal.

Max Payne checks its launcher, Tutorial scene, and quit confirmation. The exit
reference excludes the area that the game's cursor can cover. Alone checks its
launcher, menu, difficulty, and 3D scene. Its Windows ARM recording allows for
the observed slow introductory sequence.

Tomb Raider III replaces the fixed passport-animation wait with an image check
for the fully opened passport, then sends one 500 ms Enter press. Build 36's
failed native Windows and Mac browser attempts had reached that passport but
did not start the game. Original reference images are retained; only the
readiness image and recordings are added or changed.

Qualification details and original-media hashes are embedded in
`automation/provenance/catalog64.json`. The release verifier requires a first
attempt pass on all six physical native configurations, both local NVIDIA
builds, and all four browser targets for each browser-eligible addition. It
also verifies that reused qualifications have byte-identical effective files.
Three extra fresh Mac ST runs validate Tomb Raider's readiness change.
MechWarrior also passed a second fresh Windows ARM run without retries.

Jenkins 36 completed successfully with all 258 native cases, 164 browser cases,
and 32 JIT unit-test batches passing. F16's native Linux retries still show the
known mixer NULL read at `00567E06`. SimCity's Mac MTJIT retry matched its final
quit-confirmation image, then displayed the same Unknown Exception seen on
Linux MT in build 35. Neither issue is claimed fixed by this release.

The suite now contains 46 native apps plus Cinebench (282 native cases) and
44 browser apps (176 browser cases). Archive: `automation64.zip`,
2,431,847,971 bytes, SHA-256
`138dcc4916ef9b68b6b976343d82b6b1afad3d0fb75340c6623df25ee5ec99b7`.

### Force Commander and window composition: automation65

Force Commander uses its original 69-file demo distribution and installer.
The recording sets Windows 98, installs the demo, and selects 800x600 through
the game's normal registry setting. It enters Single Player, checks the
briefing and objectives, pauses the 3D scene, ends the mission, and exits
normally. Browser playback waits for the briefing menu before sending Escape;
otherwise a missed initial click can open the main-menu exit confirmation.

All six physical native configurations, local NVIDIA Win32/Win64, and all four
browser targets passed from fresh roots on their first attempt. Native profile
files in final candidate 65c are byte-identical to qualified candidate 65b.
The 206-pixel-wide 3D crop excludes one renderer-dependent edge pixel; the exit
text crop excludes the cursor. Neither demo files nor Wine files are patched.
Qualification logs, input hashes, and original-media hashes are recorded in
`automation/provenance/catalog65.json`.

The threaded browser installer exposed a Boxedwine compositor defect. A second
pass over dirty windows drew the setup background above a clean, mapped README
dialog. `XServer::draw` now composites every mapped window once in stacking
order, including cached foreground windows. The overlapping-window probe in
`tools/buildWine/probes/popup-composition.py` fails on both old threaded builds
and passes on both fixed builds. Full Tomb Raider installer/playback runs also
pass on MT and MTJIT, covering the dialog flow that motivated the old second
pass. Force Commander MT and MTJIT qualification uses the corrected runtime.

Jenkins 37 exposed a separate extraction problem before any Intel Windows app
tests started: the worker's 32-bit UnZip 5.51 rejected the 2.4 GB automation64
archive. The downloaded size and SHA-256 were correct. Windows' built-in tar
successfully extracted all 12,484 files in an isolated directory, so both
Windows stages now use `tar -xf`. Linux and Mac retain their working extractors.

This release preserves every existing app and Cinebench file byte for byte and
keeps Wine filesystem revision 49. The suite contains 47 native apps plus
Cinebench (288 native cases) and 45 browser apps (180 browser cases). Alice and
Alone in the Dark remain native-only.

Archive: `automation65.zip`, 2,513,988,077 bytes, SHA-256
`ae2cdd2ac692611c2387b69448ec56d57dbc9e0105103072de176a2930937a17`.

### MechWarrior browser memory pressure on ARM

Run MechWarrior 3's four browser targets sequentially on `linuxArm64`, retaining
one executor for the demo. Jenkins 37's concurrent ST, MT and MTJIT installers
timed out while still copying files, at 22â€“40% progress in retained screenshots.
A worker snapshot showed about 330 MB available RAM and essentially all 8 GB of
swap in use. This is separate from the Windows ARM recording's missed mission
Launch click. Other browser workers keep parallel targets. All five pipeline
simulation scenarios pass with this manifest; actual ARM serial qualification
must still confirm the effect on these installer stalls.

### Framebuffer readback after browser presentation

The threaded WebGL presenter now copies the render canvas before transferring
an ImageBitmap to the main thread. Transferring the render canvas itself clears
its drawing buffer even when `preserveDrawingBuffer` is enabled. D3D8 front-buffer
readback after Present therefore returned black in MT and MTJIT. The copy keeps
the guest's rendered pixels available; main-thread presentation is unchanged.

Build the regression probe with MinGW and run it against a browser build and
an explicit filesystem:

```bash
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror \
  tools/buildWine/probes/d3d8-framebuffer-readback.c \
  -o /tmp/framebuffer-readback.exe -ld3d8 -lgdi32 -luser32
python3 tools/buildWine/probes/d3d8-framebuffer-readback.py \
  --build project/emscripten/Build/AutomationMultiThreaded \
  --filesystem /path/to/TinyCore15Wine11.0.zip \
  --exe /tmp/framebuffer-readback.exe --output /tmp/framebuffer-check
```

It requires 60 successful HRESULT/color checks, a green result image, and
normal recorder exit. Coverage includes back-buffer locking, front-buffer
capture after Present, row orientation, and odd-width A8R8G8B8, X8R8G8B8 and
RGB565 render targets. Filesystem 49 has a separate WineD3D framebuffer
red/blue conversion defect: fixing presentation alone changes four black
corner failures into two channel-order failures. Both fixes are needed for
all checks to pass. The published full/web filesystem 50 passed all four
browser modes; its qualification is described below.

Real MT/MTJIT builds passed the probe. Fresh Force Commander MT and Tomb Raider
III MTJIT installer/playback runs also passed with unchanged filesystem 49 and
recordings. A local RTX 4070 SUPER/ANGLE microbenchmark measured roughly
0.20â€“0.25 ms extra per frame for the copy at 640x480 through 1024x768. This
measures canvas transfer/copy under concurrent load, not game frame rate or
performance on the other workers.

## WebGL framebuffer color readback: filesystem 50

The full and web Wine 11 filesystems at `/v2/50/` use source series v59.
Framebuffer downloads now reuse WineD3D's WebGL color conversion for texture
downloads. This corrects red/blue reversal in 3DMark2001 SE's original generated
image-quality BMPs while preserving row pitch and row orientation. Only
`C:/webgl/wined3d.dll`, `version.txt`, and `changes.txt` differ from filesystem 49;
regular Wine and all other runtime content and ZIP metadata are preserved.
Threaded browser engines also need `5d15301fd` or later for the drawing-buffer
preservation fix described above. Existing published engine builds remain pinned.

Both packages passed CRC/PE/GL/cache validation, Temp/URI smoke checks, and all
eight combinations of the 60-check readback probe and four browser modes.
The full package also passed Gecko and 62 native UI integration checks. The
original 3DMark installer and all four image-quality scenes completed in all
four browser modes. ST/MT used recording 66f; JIT/MTJIT used 66g's smaller second
image crop to exclude three edge-pixel differences whose cause remains open.
That recording adjustment is separate from the color conversion fix.

Fresh HTTPS downloads and both `/v2/latest` aliases matched the tested hashes.
The shared native catalog, hosted legacy catalog, native/browser automation pin,
and local web build default select 50. Full Jenkins app qualification follows
the new pin. Evidence and source/build records are under
`tmp/filesystem-v50-release`; 3DMark's Windows Intel white-sunglasses issue remains
unresolved and no demo files have been modified.

Further installed-root Intel Win64 diagnostics generated all four original
quality BMPs with `csmt=0`, and separately with `MaxVersionGL=0x30003`. Both still
show white sunglasses: the affected crop differs from the NVIDIA reference by
2,189 pixels. The alternate `shader_backend=glsl-vkd3d` also loses other textures
and is not a usable workaround. These runs reached normal exit but are
diagnostics, not image-quality qualification. The cause remains unisolated;
the incorrect output has not been accepted as a new reference. Evidence is in
`tmp/catalog-automation/3dmark66b-intel-csmt0-generated`,
`3dmark66-intel-gl33-generated`, and `3dmark66-intel-vkd3d-generated`.

An explicit Vulkan diagnostic with filesystem53 instead faults in WineD3D's
`shader_spirv_resource_bindings_init`: the fixed-function HLSL generator emits
`mul(c.texture_matrices[0], )` for `CAMERASPACENORMAL`, compilation fails, and the
draw dereferences missing shader backend data. Applying the existing WebGL
camera-coordinate patches to private native Wine modules removes that shader
error, but the four saved Vulkan scenes are black. Vulkan also does not advertise
texture generation to the independent D3D9 probe. This is not a successful
alternative backend or an accepted image reference.

The same private patches correct native GLSL sphere-map coordinates. With both
the full and web filesystem's native Wine module, the original control completes
72 of 96 coordinate cases with 121 failures; the corrected module completes all
96 cases and 2,236 assertions with no failures. All 384 coordinate components
match the frozen Windows oracle. The shader patches and modules remain private;
they have not changed the filesystem53 pin or the separate WebGL DLLs. Ordinary
GLSL still produces Intel's white sunglasses, while `glsl-vkd3d` still loses
other textures. Evidence is retained under
`tmp/catalog-automation/qualification74/texgen80`, `texgen80-web`, and the
`3dmark2001-fault77`, `shader78`, `fixed79`, `fixed80`, and `glsl81` diagnostic
directories. The initial `hlsl-texgen78` prototype has an incorrect sphere-map
formula and must not be released.

### Retry corrections and GPU references: automation66

Automation66 preserves all original demo files and updates six existing tests.
The app list remains 47 native apps plus Cinebench (288 native cases), with
45 browser apps (180 cases). Alice and Alone in the Dark remain native-only;
Thief uses Direct3D through WineD3D and retains all four browser targets.
The bundled filesystem pin advances to 50, matching Jenkins' separate pin.

* MechWarrior 3's Windows ARM recording now retries the mission Launch and
  result-screen Exit clicks until their existing image checkpoints match.
* Force Commander's Windows ARM recording confirms the briefing menu before
  pressing Escape. It retries Single Player while waiting for that checkpoint.
* Tomb Raider III's Windows ARM recording uses a short Enter press and retries
  it until a stable portion of the unpaused 3D world is visible. A transient
  controls overlay proved unsuitable: another Enter could dismiss it before
  capture. The subsequent inventory and paused-world checks remain.
* Monkey Island's Windows ARM recording moves down until the Quit selection
  is visible before pressing Enter. Fixed menu-step counts could select Resume.
  The quit-confirmation image is an exact narrower crop of the previous image,
  excluding one background pixel. All other profiles are unchanged.
* Steel Soldiers now selects browser references for Intel, Metal and Asahi,
  with a separate default browser profile. The Intel native/browser and Asahi
  browser recordings check the headquarters while the game is running, then
  open its menu with a short Escape press. The old pause/unpause sequence could leave it paused
  and waiting for a menu that never appeared. All existing reference images
  are preserved; browser profiles reuse the qualified GPU-specific pixels.
  Its browser phase limit is 1500 seconds, matching qualification: the ARM MT
  installer successfully completed after 737 seconds. Screenshot deadlines
  and success criteria are unchanged.
* F16 imports a separate registry file setting
  `HKCU\Software\Wine\Drivers\Audio` to an empty string in its isolated root.
  Wine then exposes no audio device. This is a silent automation mitigation:
  audio-device and mixer coverage are excluded, and the scheduling issue
  remains unresolved. No original F16 file, recording or reference is changed.

Wine's [audio initialization](https://github.com/wine-mirror/wine/blob/wine-11.0/dlls/mmdevapi/main.c)
treats that empty Audio value as an explicit choice of no driver.

Qualification details are embedded in `automation/provenance/catalog66.json`.
All four Windows ARM recording changes passed fresh normal and control runs.
Controls omit the initial action, or change Monkey Island's initial selection;
logs verify that recovery input actually occurred. Steel Soldiers passed
Win32/Win64/Linux native and all four browser targets on each of the three
browser workers. Two additional fresh Win64 runs passed with crash-dump capture
enabled; no new crash dump appeared. F16 passed fresh Win32/Win64, all four
local browser targets, and ARM browser MT. Every qualification used one attempt. Native and physical
browser tests used filesystem 49; local F16 browser tests used 50. Regular Wine
is unchanged between those filesystems. Full Jenkins coverage follows the new
archive and filesystem pins.

Paired F16 diagnostic traces also retain the 25 ms game timer in both cases,
but create the 100 ms mixer timer at `0x0043bd80` only with audio enabled. That
callback calls `0x0043bda0`, which calls the mixer at `0x00567d9c`. Both diagnostic
runs passed all ten original checkpoints. Those traces establish removal of the
faulting timer path, not a repair of priority scheduling or an audio regression
test. The untouched F16 executable retains SHA-256
`a64e184baa19ad1b1bffb9076c665ad52f6c76c2351bdcd787d6387f84beaad5`.

Jenkins 38 also exposed two unresolved failures. A Win64 Steel Soldiers attempt
crashed in Intel `igxelpicd64.dll` 31.0.101.4502 at offset `0x62a47`; another exited
early without a failed screenshot or Windows crash event. The driver location
alone does not establish a driver defect. A separate attempt visibly remained
paused, which motivated the recording correction above. Contraptions' first
Win64 attempt stayed on its main menu despite repeated Play clicks and timed
out; the second attempt passed. Its cause is not yet isolated. Neither issue
is claimed fixed by a passing qualification, and no demo has been patched.

Archive: `automation66.zip`, 2,514,180,731 bytes, SHA-256
`2d8b5f97211c1d0d80a65383adaa51742fac3be31eb09727631666f61cfa3da9`.

### Jenkins 39 and hidden native desktop rendering

Jenkins 39 passed all 180 browser cases on their first attempt, all 288 native
app/benchmark cases, and all 32 browser unit-test batches. Its only app retry
was Force Commander Win64: the first attempt matched every play checkpoint,
then crashed at Intel `igxelpicd64.dll` 31.0.101.4502 offset `0x62a47` while
exiting. The second attempt passed.

The retained dump, exact executable and matching PDB identify this call as
SDL's desktop renderer clearing its color buffer during `SDL_RenderPresent`,
through `KNativeScreenSDL::present`. It is the hidden desktop drawable, not the
game's OpenGL drawable. `videoOption` is `VIDEO_HIDE_WINDOW`, and the faulting
thread's SDL TLS window/context correctly match that desktop renderer; this
dump does not establish a context-binding mismatch or an Intel driver defect.

Native `-hideWindow` now skips desktop renderer submissions. Software
composition still supplies recorder and local-server captures, and logical
visibility and frame notifications are retained. Guest OpenGL rendering and
visible desktop rendering are unchanged. Renderer initialization is retained:
an earlier private variant that omitted it caused installer faults and was
rejected. The native input regression checks actual capture pixels and verifies
that an existing SDL software renderer's backing surface remains untouched.

A separate private Steel Soldiers Win64 run hung after its 3D checkpoint in
Intel's implementation of the guest `glMapBufferRange` call, while Wine's main
thread waited for its buffer allocator. This differs from the hidden desktop
`glClear` crash and remains unresolved. The unchanged Jenkins binary passed a
fresh control, and the rendering change passed two fresh Win64 repeats
and Win32 AbiWord/Force Commander/Steel Soldiers runs. These passes do not
establish that the buffer-map hang is fixed.

### Cities in Motion: native capability check

The original 1.0.21 demo requires `GL_SGIS_generate_mipmap` during initialization.
Its `GSystem.dll` checks that extension alongside multitexture and texture
compression before logging its minimum-OpenGL error. Boxedwine's native
extension filter omitted this capability because it adds no entry points.
The filter now preserves it when the host advertises it; WebGL is unchanged.

On the local NVIDIA host, the standalone automatic-mipmap regression passed
directly. The previous Boxedwine runtime failed only the extension advertisement
while all six texture checks passed. The updated runtime passed advertisement,
generation, regeneration and disablement through both Wine EGL and GLX.
The original demo then initialized without the capability error and reached its
main menu. The final native recording candidate subsequently passed fresh,
single-attempt installation and gameplay runs on all six Jenkins platforms,
including Linux ARM. Each reached the original tutorial world, pause menu and
normal exit. The final candidate's selected profiles and shared files were
checked byte-for-byte against each tested archive. Publication is pending.
Cities in Motion is OpenGL-only and is not being qualified for Emscripten.

### Descent 3, MechCommander 2 and Force Commander: automation67

Automation67 adds Descent 3 and MechCommander 2 while preserving all original
installers and game files. It contains 49 native apps plus Cinebench (300 native
cases) and 46 browser apps (184 cases). Alice, Alone in the Dark and MechCommander
2 are native-only. OpenGL-only games remain native-only; Descent 3 and Thief use
their Direct3D renderers through WineD3D for browser tests.

Descent 3 installs the original Demo 2, selects Direct3D with low-detail settings,
and uses its existing `-NoMultitexture` option to avoid the original bump-map bug
documented above. The recording checks the first mission's rendered world before
pausing, then checks pause, abort and normal exit. Checking the world before
Pause avoids freezing a varying lighting/dither frame. Windows ARM waits for
populated briefing text and uses longer Escape/Q presses with bounded recovery.
The same native world reference passed on every GPU. All six physical native
targets and all twelve physical browser combinations passed fresh single-attempt
runs. Four local browser targets passed too. The four browser targets run
sequentially on the 16 GB Linux ARM worker to limit peak memory use.

MechCommander 2 installs the original demo and checks the campaign HUD, selected
unit command icons, the rendered world, pause and normal quit. Windows ARM uses
500 ms clicks and retries Load, the minimap camera move and exit actions only
while waiting for their next image checkpoint. A fresh control deliberately
omits Load and the minimap click; both recovery actions occurred and the unchanged
world/pause/exit checks passed. All six physical native targets passed without
runner retries. Browser automation remains excluded because of the confirmed
original cinematic timer bug above; no demo code was patched.

Force Commander's Intel recording now confirms the briefing menu after Single
Player, with click recovery until that checkpoint, before sending Escape.
Jenkins 40's Win32 first attempt had remained on the main menu. Fresh Win32,
Win64 and Linux x64 runs passed, as did three controls omitting the initial
Single Player click. The controls exercised recovery, and the existing 3D and
exit checkpoints are unchanged. Other GPU profiles are unchanged.

Qualification and input hashes are embedded in
`automation/provenance/catalog67.json`. Full archive CRC validation, comparison
of every preserved member, preparation of all 46 browser apps and verified-cache
reuse passed. Filesystem 50 is unchanged. Archive: `automation67.zip`,
2,716,132,943 bytes, SHA-256
`e3faa0c0c6d996a08f19e247936d1a5c4732d1258a7b35bdcf6547f9fd721413`.

### Tomb Raider III: automation68

Jenkins 40's single-threaded Mac browser run missed Enter on the open New Game
passport. Automation68 adds a browser profile with a 100 ms Enter press and
bounded Enter recovery until the existing world-ready image matches. A candidate
that waited for the transient Controls overlay was rejected: three failed local
runs had already reached the correct 3D world, with exact matches to that world
crop. The final recording then checks inventory, the paused world and normal exit.

All four browser targets passed fresh first-attempt runs on Linux x64, Mac and
Linux ARM, plus all four local Windows browser runs. Two additional controls on
Mac and local Windows deliberately omitted the first Enter; recovery occurred
and the same later checkpoints passed. All existing archive files, including
native recordings, reference images and original demo media, are unchanged.
The 17 additions are confined to Tomb Raider III's browser profile and reuse an
existing qualified world image.

Qualification is embedded in `automation/provenance/catalog68.json`. Full ZIP
CRC validation, comparison of every preserved member, preparation of all 46
browser apps and verified-cache reuse passed. There are still 300 native cases
and 184 browser cases. Filesystem 50 is unchanged. The published archive was
downloaded in full and its checksum verified: `automation68.zip`,
2,716,314,486 bytes, SHA-256
`7ceb69c295977a55386dfd959485aeeb6ead83e12f16ad618ca023f65c96680c`.

### Recovering interrupted browser progress uploads

A local Motorhead MT run completed its installer with exit code 111, but the
runner waited until its 900-second phase timeout. Chromium's log retained the
successful guest shutdown: one earlier failed progress POST had rejected the
client's shared promise, preventing all subsequent log and result delivery.

Each flush now recovers from the previous rejected upload and advances its
output cursor only after acknowledgment. Flushes remain serialized, including
the final filesystem/result handoff. Unacknowledged lines are retained for the
next flush; a lost acknowledgment can therefore duplicate diagnostic lines.
Successful guest exit, filesystem synchronization and browser-error checks are
unchanged.

All 11 client tests and 21 Python runner tests passed. The new interrupted-upload
regression fails against the previous client. Two fresh, complete Motorhead MT
runs passed without app retries: a normal run and a control rejecting one log
upload in each of its three phases. The control retained the interrupted output
and delivered all three successful results. No archive or demo changes are
needed for this harness fix.

### Links 2003 memory use on Linux ARM

Jenkins 41 exhausted all three Links 2003 MTJIT attempts on the 16 GB ARM
worker. Its first JIT attempt also lost the renderer. The kernel recorded four
global out-of-memory kills at 05:17:07, 05:18:07, 05:19:28 and 05:20:52 UTC on
December 2, 2026; each corresponds to Chromium's killed-tab diagnostic. These
kills preceded the private qualification runs on that worker.

Links now uses the existing `sequential_labels: ["linuxArm64"]` policy. Jenkins
keeps the demo on one worker and runs its four targets sequentially on ARM;
Linux x64 and Mac retain parallel targets. The original archive, filesystem,
recordings and success checks are unchanged.

Fresh sequential ARM ST and MTJIT cases passed on their first attempts with
the exact Jenkins 41 app and runtime inputs. Their process trees peaked at
4,931,936 and 5,059,536 KiB RSS respectively. All five pipeline harness scenarios
passed. Further private MT and JIT qualification must run without overlapping
browser CI: a private MT run was stopped by its memory guard, and two Jenkins
Thief renderer kills overlapped that private run. Those Thief retries are
confounded by the additional memory load and do not establish a demo defect.
The remaining private ARM batch was stopped before continuing qualification.

### Screenshot results and recovery input

The recorder used to capture a screenshot and send overdue `WHILEWAITING`
input in the same slice, before consuming the comparison result. It could
therefore accept an image of an open menu after a recovery Escape had closed
that menu. Both the synchronous browser comparison and the native/threaded
comparison had this ordering problem. A Mac Force Commander MT failure reached
the pause-menu and world checkpoints but subsequently showed the unpaused
world; this prompted the regression investigation.

Recovery now runs only after a failed comparison or an unavailable capture.
Pending and successful comparisons cannot trigger another recovery input.
The comparison worker receives its work state before notification and waits
with a predicate, preventing lost notifications and spurious comparisons.
Held recovery inputs are still released before advancing the recording, and
`DONE` retains its normal exit recovery.

`make -C project/linux test-native-input` exercises the real recorder and
software screenshot path. Its overdue-recovery regression fails against the
previous implementation and passes with the fix. It also checks that a mismatch
and a missing first frame still permit recovery, with balanced button release.
No demo, image, filesystem or archive changes are required for this engine fix.

Fresh, single-attempt Force Commander runs passed on native Win32 and Win64,
all four local browser targets, and Mac browser MT. Initial local MT validation
reached every image but exceeded the overall 900-second phase deadline during
overlapping private runs. Initial JIT validation completed all game phases but
hit a Windows profile-cleanup lock. Fresh MT and JIT runs subsequently passed
with the same binaries and unchanged success criteria; neither initial run is
counted as a passing qualification.

### Browser profile storage on Linux ARM

Jenkins 42's Castle ST, MT and MTJIT runs reached guest exit 111 but failed the
IndexedDB flush with a closing database connection. Chromium also logged an
IndexedDB write error and failures to write cache indexes. The worker's `/tmp`
is an 8 GB tmpfs and had about 1.6 GB free when inspected, while its disk had
over 300 GB free. There were no corresponding kernel OOM kills. Four inactive
profiles from interrupted private runs were verified against their recorded
commands and removed, freeing about 660 MB.

The runner now creates each unique temporary browser profile under the app's
output directory. This keeps its databases and caches on the workspace disk
and avoids consuming tmpfs space and RAM for them. Attempts still start clean;
phases share only that attempt's profile. Cleanup failures remain failures.

The existing real-HTTP retry test now checks the profile location, absence of
prior-attempt data and removal after use. It fails against the previous runner;
all 21 runner tests pass with the change. Castle passed fresh first-attempt runs
in all four local browser targets, running concurrently, with successful
IndexedDB flushes and profile cleanup. All four Castle browser targets
subsequently passed on Linux ARM in Jenkins 43.

### Native recording recovery: automation69

The archive changes two playback scripts. Steel Soldiers' Intel profile no
longer compares the transparent Quit Mission text against a background that
can show different parts of the 3D scene. It retains the preceding 3D checkpoint
and both following confirmation images, with bounded Quit Mission click
recovery until the first confirmation matches. Linux x64, Win32 and Win64
passed fresh complete runs. The initial private Win64 installer failed with an
InstallShield iKernel class-registration error before playback; its fresh
repeat passed. That intermittent installer failure remains unresolved.

Links 2003's Windows ARM profile retries the initial display-device OK click
only while waiting for the unchanged create-player dialog. Jenkins 42's first
attempt had matched the display dialog but remained there after the click.
Both a fresh normal run and a control omitting the initial click passed on the
physical Windows ARM worker; the control log confirms that recovery was used.

All original demo files, reference images, other profiles and browser scripts
are unchanged. The archive retains 49 native apps plus Cinebench (300 cases)
and 46 browser apps (184 cases), using filesystem 50. Every preserved ZIP
member and the archive CRC were checked, and all browser overlays prepared
successfully with verified cache reuse. Both runners use `automation69.zip`,
2,716,327,000 bytes, SHA-256
`8ff06b9d0da33cee6a39572d7f4deede29ec94de9a99de5c70f6efdd71180d66`.
The published archive was downloaded in full and verified against that size
and hash before updating the runners.

Build 43 completed all 300 native cases successfully and passed 182 of 184
browser cases. Only Force Commander MT and JIT on Linux ARM failed; the memory
and recording findings are described above. All four Castle browser cases and
all four Movies cases passed. Movies Win32, MechCommander 2 Windows ARM and
Steel Soldiers Windows ARM each required a native retry. The Mac ST Star Wars
Galactic Battlegrounds retry reproduced its previously observed guest fault.

### 3DMark03 original FMOD startup/shutdown race

The unmodified 3DMark03 installer and DLL can render the Wings of Fury and
Mother Nature image-quality frames in native Win32/Win64 and browser ST/JIT.
The MT and MT JIT browser trials instead faulted at `fmod.dll + 0x109ca`, reading
address `0x54` through a null mixer pointer. The original packed DLL's SHA-256 is
`30ff0cb137f059e8ddf4db12beb6b8ea040c280c9379af05abc721acd2866d9f`.
The older website overlay's replacement FMOD DLL is not used in these trials.

3DMark03's startup capability check opens DirectSound output with
`FSOUND_Init(48000, 1, 0)`, queries the sound system, then calls `FSOUND_Close`.
A small independent caller reproduced the same fault with the original DLL
on both browser MT targets. Immediately before close, the mixer pointer and
worker handle were valid, but the DLL's worker-finished byte was still 1.
Close returned after clearing the mixer and handle. The delayed worker then
entered, cleared that byte and dereferenced the now-null mixer. Disassembly
confirms that the worker clears the byte on entry, while shutdown uses it to
decide whether to wait. The close path does not wait for a worker that has not
yet entered.

The same caller completed without the fault on native Win32/Win64 and browser
ST/JIT. A browser MT JIT control delaying close by one second also completed.
These are diagnostic observations, not successful automation cases: their
recordings deliberately wait after the caller finishes. The evidence and
caller source are retained under
`tmp/catalog-automation/qualification69/3dmark03-fmod`.

The DLL requests time-critical worker priority, while Boxedwine's `setpriority`
remains a stub. A direct Windows host run of the same small caller completed
without the fault. A separate host debugger control suspended the original
DLL's mixer thread at creation (`fmod.dll + 0x109b1`) and resumed it only after
the caller returned from `FSOUND_Close`. Close cleared the mixer while the
worker-finished byte remained 1. On resumption, the worker produced the same
access violation at `fmod.dll + 0x109ca`, reading address `0x54`, and the process
exited with `0xc0000005`.

The control changed thread scheduling, not the DLL's code or data. Its caller
added only a debugger notification after close; that caller also completed in
the ordinary host run. The original DLL hash was checked before and after.
This demonstrates the lifetime race outside Wine and Boxedwine under the
controlled ordering. It does not establish its frequency under ordinary
Windows scheduling or its behavior on the demo's intended older OS. Source,
input hashes and both host logs are retained in
`tmp/catalog-automation/qualification69/3dmark03-fmod/windows-scheduling69`.

Disabling the Wine audio device is insufficient: startup then stops at
`FSOUND_GetDriverCaps` with an invalid-parameter error. Neither the demo nor its
DLL has been patched, and no arbitrary delay has been added to Wine or Boxedwine.

The native `3dmark03-69d` candidate passed fresh, single-attempt runs on Linux
x64, Mac, Intel Windows x86/x64 and Windows ARM. All ten installation/playback
phases returned 111. Each run generated and checked the original Wings of Fury
and Mother Nature frames, then exited both the program and the image viewer.
Earlier runs generated both correct scenes but failed the NVIDIA reference on
the other GPUs. The candidate adds references captured from those GPUs; its
new Mother Nature crops cover the textured right bank, excluding variable water
particles. Existing NVIDIA and browser recordings are unchanged. The first ARM trial generated
both original frames and exited the benchmark normally, then failed the first
image-viewer comparison against the placeholder Intel reference. The reviewed
Asahi crops differed by three recorder pixels for Wings and one for Nature;
the scene geometry, materials and lighting were correct. A candidate with those
two actual Asahi crops passed a fresh independent replay with the build48 ARM
runtime and published filesystem53 in 460 seconds. Both phases exited 111 on
their first attempt, with all ten installer and ten playback checkpoints in
order. Neither script nor demo files changed. Results, input hashes and original
phase logs are retained in
`tmp/catalog-automation/qualification74/native-arm76-3dmark03`. All six physical
native configurations now have successful trials; publication and current
browser qualification remain pending. The original FMOD race still excludes
the two threaded browser modes.

### Restoring shared browser OpenGL contexts

Original 3DMark05 MT and MT JIT trials using the main browser canvas failed with
`undefined.createTexture`. The existing concurrent-context and late-context
probes reproduced the same class of fault at `bindFramebuffer` on the previous
MT runtime. A sequential context/texture probe already passed, so a single
successful context switch did not cover this case.

OpenGL calls dispatched to the shared UI thread now restore the calling guest
thread's context before drawing, reading back or swapping. The SDL backend
retains the actual WebGL context handle and restores it on that owning thread,
with context-map lookup protected by its mutex. Lifetime/control calls remain
available without a current-context restore; worker-private dispatch is
unchanged.

Both reproductions passed on MT/MT JIT with the main canvas and on all four
default browser targets: 12 cases, with 4,766 checks and 512 texture copies in
the concurrent probe, and 4,878 checks and 520 copies in the late-context probe.
Fresh original 3DMark05 MT and MT JIT main-canvas runs then passed installation,
all three rendered-frame checks and normal shutdown. These runs use the locally
packaged filesystem 51 candidate; its publication and broader qualification
are separate from the engine fix.

### Screenshot freshness and input pacing

Playback must not accept an old OpenGL image that has been replaced on screen.
Force Commander's pause menu exposed this: a diagnostic recording closed the
menu, then asked for it again. The old runtime accepted the cached menu without
reopening it and timed out at the next checkpoint. With fresh readback, the
same recording needed its actual Escape recovery before matching the menu,
then completed the remaining checkpoints and normal exit.

The capture service tags readbacks with their swap sequence. A cached image is
valid if no later swap has replaced it; otherwise playback requests a new
readback and yields to the guest. Once that request completes, playback can
consume it even if rendering has continued. Requiring the latest swap on every
poll can indefinitely delay a consumer behind a continuously rendering game.
While a renderer is active, pending capture does not trigger recovery input.
If rendering goes idle, bounded recovery remains available to resume it, but
stale pixels still cannot satisfy the checkpoint. A pending GL image must not
fall back to the GDI desktop.

A matched screenshot also sets a four-second settling delay. Reading settings
such as `MODIFIERS`, `TIMEOUT` or `PRESSDURATION` previously reset that deadline
before the next input. Playback now honors the deadline before processing those
settings. The native input regression suite exercises this real capture-to-input
path, static images, stale images, continued rendering, pending readback, idle
recovery and balanced button release. Run it with
`make -C project/linux test-native-input`.

### Recording recovery and fresh screenshots: automation70

The archive adds browser profiles for Force Commander with intro dismissal,
an explicit briefing checkpoint, mission objectives, the paused 3D scene and
normal exit. It passed fresh single-attempt runs on all four browser targets
on Windows, Linux x64, Mac and Linux ARM64 using the committed screenshot
freshness and input-pacing fix. Native Win32, Win64, Linux x64 and Mac also
passed their unchanged recordings. The separate closed-pause control required
actual recovery input before matching the menu and then exited normally.

Linux ARM64 uses two 15-second settling waits around the objective/pause
transition and a 30-second Escape recovery interval. Other platforms use the
qualified five-second recovery interval. The ARM recording's commands and
reference bytes were mapped into its separate profile and checked by archive
preparation; all platforms retain the same screenshot gates and normal exit.

Movies' Intel and NVIDIA native profiles now use the Escape intro recovery
already used by its other profiles. Five affected-profile runs passed. Steel
Soldiers' Windows ARM profile retries its Exit-menu click; both its normal run
and a control omitting the initial click passed. These changes affect three
existing script files. Force Commander adds 50 browser-profile files. Existing
demo files and reference images are unchanged, and filesystem 50 is retained.

Both runners use `automation70.zip`, 2,716,526,463 bytes, SHA-256
`ec807bc9b946bc7701cd017f9c9298f16b5e5b08cbe079a0a54aaf12ad819813`.
Every unchanged archive member and the complete published HTTPS download were
verified. The native matrix remains 49 apps plus Cinebench
on six targets (300 cases); the browser matrix remains 46 apps on four targets
(184 cases). Force Commander runs sequentially on Linux ARM64 and has a
1,800-second outer phase limit. No demo executable was patched.

### Monkey Island quit dialog: automation71

Jenkins build 44 reproduced the same one-pixel quit-dialog mismatch on native
Linux x64, Linux ARM64 and Mac. The animated character could enter the bottom
right edge of the 198-by-24 comparison region. The Intel, Asahi and NVIDIA
profiles now use the existing Adreno profile's 170-by-24 region, with each
reference image cropped directly from its previous pixels. The matching
tolerance and all earlier interaction, dialogue and menu checkpoints are
unchanged. The three failed captures match the narrower region exactly.

Seven fresh single-attempt runs passed: local Win32 and Win64, both Intel
Windows targets, Linux x64, Linux ARM64 and Mac. Each completed installation,
all ordered screenshot checkpoints and normal exit code 111. Only three play
scripts and three cropped reference images changed. Browser and Adreno
recordings, all original demo files, and filesystem revision 50 are unchanged.

Both runners use `automation71.zip`, 2,716,547,504 bytes, SHA-256
`c7f1da81cbaa4bc673b6310a7b76e79709e3fdd63d374e9aa94c712baf3a5ed3`. Every other archive member, ZIP CRCs, full browser
preparation/cache reuse, and the complete published HTTPS download were
verified. The matrix remains 300 native cases and 184 browser cases.

Build 44 also recorded an ARM MechCommander2 installer stall at 28%, copying
`music19.wav`; its second attempt completed all three phases. That intermittent
stall remains under investigation and is not addressed by this archive.
Force Commander on Windows ARM64 also matched its pause-menu checkpoint but
then failed the paused-world comparison with the menu closed; a fresh second
attempt passed. Its failed screen, original recording and logs are retained
for input/capture timing investigation. This archive does not change that
recording or claim to resolve that retry.

### Jenkins retry fixes: automation72

Build 45 completed all 300 native cases, with first-attempt retries for
MechCommander2 Win32 and Force Commander Windows ARM64. Before it was stopped,
134 of 139 completed browser cases passed; Monkey Island's four browser targets
and Descent 3 MT failed. The aborted build is not a complete matrix pass.

MechCommander2's selected-unit comparison now retains the Razorback name but
excludes the moving health bar over the adjacent text. The 81-by-11 region
becomes 45-by-11, cropped from each existing reference. Seven affected native
platform/architecture cases passed with every checkpoint and exit code 111.
The Adreno profile is unchanged.

Monkey Island's transparent quit prompt allowed both an animated rope and the
character to overlap the comparison. All five profiles now use a 104-by-24
region containing the stable middle of the same prompt. The reference pixels
come directly from the previous images; matching tolerance and the interaction,
dialogue and menu checkpoints are unchanged. Native qualification covers eight
platform/architecture configurations on filesystem 50, including three fresh
normal Linux runs. Final filesystem 52 qualification passed Win32/x64 native
installation/gameplay and all four browser targets on local Windows, Linux x64,
Mac and Linux ARM64, without retries.

The default/browser install script also allows 900 rather than 600 seconds to
reach the first license screen. A fresh ARM MT run with an extended diagnostic
budget completed installation in 674.64 seconds and gameplay in 329.04 seconds,
without additional input. Live samples showed continued installer/file activity;
the earlier failure was before the first checkpoint. Total installation time
is not the first-checkpoint time. Final browser qualification uses the bounded
900-second first checkpoint, unchanged subsequent 600/1800-second checkpoints,
and a 1800-second outer phase timeout. Native-specific installer profiles are
unchanged. This startup allowance alone did not fix repeated ARM MT installer
stalls: three bounded runs still failed. Read-only guest-memory samples traced
the stall to the original InstallShield cleanup helper's timer retaining the
Win16 lock while scanning files. Filesystem 52 fixes Wine's `GetMessage16` and
`PeekMessage16` to yield for timer/paint messages and restore nested lock
ownership, preserving `PM_NOYIELD`. The final packaged ARM MT case passed
installation in 632.50 seconds and gameplay in 341.50 seconds on its first
attempt. No installer, helper or game binary was modified.

Force Commander's Adreno recording uses shorter menu key presses, preserves
longer mouse presses, and keeps Escape recovery enabled until the paused-world
image matches. Two normal fresh runs passed. A separate control deliberately
closed the menu after its checkpoint; five recovery presses reopened it and
the run completed. Only the Adreno play script changes, with all images and
original demo files retained.

Descent 3 now uses the default worker-owned WebGL context. The original game's
scanline catch-up loop draws every overdue row before wrapping the scanline.
On ARM MT, synchronous dispatch to the page rendered about 488 draw calls per
second while the loop required roughly 850, creating progressively more work.
The rendering loop advanced slowly rather than deadlocking. With the worker-owned
context, the previously failing ARM MT play phase completed in 213.54 seconds
instead of timing out after 1800 seconds. All four browser targets passed on
each of local Windows, Linux x64, Mac and Linux ARM64, using unchanged game
files, recording checkpoints, images and the original 600-second play timeout.

Both runners use `automation72.zip`, 2,716,718,360 bytes, SHA-256
`e4c0eecd5b940c55d38dcf5dd901d57266d54319df22309803600ba4eeacdea4`.
Exactly 22 existing script/reference files and the separate filesystem pin
change; no demo files change. ZIP CRCs, every preserved member, all 46 prepared
browser apps, cache reuse, profile selection and the complete published HTTPS download were
verified. The suite remains 300 native cases and 184 browser cases on filesystem
revision 52. The Descent and other physical native recording qualification above
used filesystem 50; the full Jenkins run covers the combined filesystem 52 pin.
Detailed qualification and these input identities are in
`automation/provenance/catalog72.json`.

Separate intermittent observations remain recorded: a private native Linux
Monkey Island startup produced a black screen before its first checkpoint;
three subsequent normal runs, three debugger-launched runs and three fresh
MechCommander2-to-Monkey-Island pairs passed. The ordering reproduction used
no debugger attachment. An earlier browser worker ErrorEvent and the earlier
ARM MechCommander2 installer
stall have not been reproduced or assigned a proven cause. Immediate browser
error reporting prevents waiting for a guest exit that may never occur, but
does not claim to fix the underlying worker fault. These are not classified as
demo bugs or represented as successful runs.

Automation also retains uncaught worker stacks in `chrome.log` before Emscripten
forwards them to the page as an opaque Event. Earlier demo matrices predate this
observer; it passed separate real Chrome worker success/failure controls and
Castle on all four Emscripten targets. The final filesystem 52 Monkey Island
matrix also includes it. It shares the existing graphics-test observer and
does not change the runtime WASM.

### Cities in Motion and retry recovery: automation73

`automation73.zip` adds Cities in Motion as a native OpenGL recording. It
installs the original demo, enters the tutorial, checks the rendered world,
opens the pause menu and exits. Fresh runs passed on all six Jenkins native
configurations using the exact build 46 runtimes and filesystem 52. Its Intel,
NVIDIA, Adreno, Asahi and Metal profiles retain the qualified renderer-specific
world images. It is listed under `native_only_apps`; no browser support is
claimed for this OpenGL-only demo.

MechWarrior3 now waits for the pilot-entry dialog before typing, recovering a
missed Instant Action click. Normal and deliberately omitted-click runs passed
on local NVIDIA Win32/x64 and all six physical Jenkins native configurations.
The new pilot-entry crop is identical across those profiles. Existing image
references are unchanged. On Windows ARM, read-only input/frame samples also
showed relative cursor motion of approximately 1.3 times the recorded movement,
with an offset that changed after entering the cockpit. The Adreno recording
clamps the cursor to screen edges before the mission-exit menus and uses the
measured coordinates thereafter. Both a normal run and a control omitting all
six relevant initial clicks passed every ordered checkpoint and exited with
111. This fixes the recording; the origin of the relative-motion behavior has
not been assigned to the game, Wine or Boxedwine.

Alone in the Dark's Adreno recording holds Enter for 500 ms when starting the
game and restores short key presses afterward. Force Commander's Adreno
recording rechecks the pause menu after the world checkpoint, before clicking
End Mission. Each passed both a normal run and a control exercising recovery.
WinTrek repeats its briefing-dismissal click until the controls checkpoint
matches; twelve local normal/control cases passed across Win32, Win64 and all
four browser targets. These changes retain the original demo files and all
existing reference images.

The archive is 2,958,558,199 bytes, SHA-256
`ef64e7a0bab134880734dcce11d618f083377af836188c5097d18efb74b4cd05`.
Seven existing recording files change; four pilot-entry
images and 106 Cities in Motion files are added. Every retained archive member,
ZIP CRCs, all 46 prepared browser apps, cache reuse, native profile references
and the complete published HTTPS download were verified. Both runners consume
these packaged recordings directly, with no recording patches. Filesystem 52
remains the shared pin. The suite now contains 306 native cases including
Cinebench and 184 browser cases. Detailed input identities and qualification
are retained in `automation/provenance/catalog73.json`.

Build 46 passed all 300 then-current native cases and all 184 browser cases;
all browser cases passed on their first attempt. Native retries still included
Tropico's ARM memory panic and MechCommander2's missing Windows ARM HUD. Those
intermittent issues are not claimed fixed by this archive. Jenkins now also
restores its own disconnected Windows desktop session before graphics tests,
while refusing to displace a different logged-in console user.

### 3DMark05 and vkQuake: automation74

`automation74.zip` adds the original 3DMark05 installer and three image-quality
scenes (Return to Proxycon, Firefly Forest and Canyon Flight). Each run verifies
ten installation and thirteen play checkpoints, including three saved scene
images through the independent image viewer. Native recordings passed all six
configurations; five earlier checks used filesystem50, while the ARM check used
the exact build46 runtime and filesystem52. The selected scripts, references and
original game files are identical to the final archive. Regular native Wine in
filesystem53 is byte-identical to filesystem52; the full Jenkins run remains
the qualification of the combined new pins.

The final filesystem53 full ZIP passed all four browser targets on Windows,
Linux x64 and Mac; each also passed web JIT. ARM passed full/web JIT after all
four targets passed with the identical new WebGL DLL, totaling 17 packaged
game runs plus four ARM diagnostic runs. Every run passed on its first attempt.
The ARM references reuse three previously qualified native Asahi scene images;
the broken black-water output was not accepted as a reference. The Wine fix
emits only active clip distances to avoid shader varying-slot exhaustion.
All 32 packaged clip-probe cases pass: full/web, four targets and four hosts.

3DMark05 uses renderer-specific WebGL profiles and a 1,800-second phase budget.
Its four targets run sequentially on ARM Linux. The app opts into Chromium's
`HigherRendererMemoryLimit` feature on Linux only: the original ARM renderer
exceeded its 8 GiB data-segment limit while entering play. The feature raises
that limit to 16 GiB; the browser sandbox and normal phase lifecycle are retained.
Native Linux selects `native-mesa,native-intel`, so the new Mesa recording is
used where present while existing demos keep their Intel profile fallback.

vkQuake runs only on native Vulkan. It opens the original shareware map, pauses
at a fixed view, saves the original game's TGA output and checks two image
regions. All six physical native configurations passed with the same reference
pixels, including MoltenVK on the Mac. The Mac automation bundle now enables
Vulkan and links/signs the already-pinned MoltenVK library. Profile aliases
contain byte-identical qualified recordings and images. No browser Vulkan
support or demo-code modification is claimed.

The archive is 3,279,733,700 bytes, SHA-256
`af855890dada5a908369516aa0c4b12012d3be8c14445ea92ff280a864d9d51c`. It adds 333 members for these two apps and updates only the
bundled filesystem pin among previous members. All prior app and benchmark
files are preserved. Full archive preparation of 47 browser apps, cache reuse,
native reference paths and the complete published HTTPS download were verified.
Both runners select filesystem53. The suite has 318 native cases including
Cinebench and 188 browser cases. Detailed qualification is embedded in
`automation/provenance/catalog74.json`. Broad Jenkins qualification follows
publication; the previously documented Tropico and MechCommander2 native
intermittent failures are not declared fixed by these additions.

### 3DMark Vantage browser capability limit

Vantage is not yet included in the shared automation archive. Its original
installer and functional GPU/feature benchmark have passed native Win32 and
Win64 trials. Further worker trials and remaining limits are recorded below.

The browser trial reaches the original application's insufficient-hardware
dialog, which specifically requires DirectX 10. The independent
[`d3d_feature_levels_probe.c`](../testing/wine/tests/d3d_feature_levels_probe.c)
confirms the limitation on all four browser targets with the published full
filesystem 53 and the build 46 browser runtimes. `D3D10CreateDevice` and
`D3D11CreateDevice` requesting feature level 10_0 return `E_FAIL` (`80004005`);
allowing lower levels succeeds at 9_3. The same executable on native Win64,
on the same NVIDIA PC and filesystem 53, creates both requested devices and
reports a maximum level of 11_0.

The same probe also succeeds on the Intel Win64 and Adreno WinARM64 Jenkins
workers, using their build 47 native runtimes and filesystem 53. Both create
D3D10 and exact-level-10_0 devices and report a maximum level of 11_0. These
checks use fresh roots in the workers' interactive desktop sessions; the
headless Intel worker therefore has the basic graphics capability needed for
further native Vantage trials. This probe alone does not qualify the benchmark.
Results are retained in
`tmp/catalog-automation/qualification74/vantage-caps75b-workers-proof.json`.

This matches the explicit 9_3 ceiling in
[`webgl-adapter-context-caps-against-wine-11.0.patch`](../d3dToWebGL/webgl-adapter-context-caps-against-wine-11.0.patch).
Browser Vantage remains unsupported by the current backend. Raising an advertised
capability or accepting the warning screen would not establish working D3D10.
No demo files, Wine capabilities or reference images were changed for this check.
These are capability diagnostics, not successful Vantage automation runs.

Build the probe with
`i686-w64-mingw32-gcc -O2 -Wall -Wextra d3d_feature_levels_probe.c -o feature-levels.exe -ld3d10 -ld3d11`.
It prints all three query results and exits normally when the queries finish;
exit zero alone does not imply D3D10 support. Inputs, results and the original
application's warning are retained under
`tmp/catalog-automation/qualification74/vantage-caps`.

### Native Vantage worker trials

Fresh complete trials with the private filesystem54 candidate passed on local
NVIDIA Win64, Intel Win32 and Win64, Adreno WinARM64 and Mesa Linux x64. A local
NVIDIA Win32 trial also passed with the web filesystem54 ZIP. All five installer
checkpoints and all five playback checkpoints matched the unchanged NVIDIA
recording, including the completed-results screen after the original GPU and
feature tests. Both phases exited with 111 on their first attempt. The physical
worker runtimes were copied from build47; no demo files or reference images
were modified. Input hashes and ordered checkpoint verification are retained in
`tmp/catalog-automation/qualification74/vantage-full75-proof.json`.

The Mac build47 runtime with that same filesystem does not create a D3D10 device
or an exact-level-10_0 D3D11 device: both queries return `80004005`. Its maximum
successful feature level is 9_3. The independent probe completed normally, and
the full benchmark was skipped on that configuration. This is a limit of the
tested graphics backend, not a finding that the original demo is defective.
The probe output and runtime identity are retained in
`tmp/catalog-automation/qualification74/native75-mac-evidence`.

Fresh explicit OpenGL and Vulkan probes on that Mac runtime both confirm the
same limit: D3D10 and exact level 10_0 creation fail, while the maximum successful
level is 9_3. Both probes exit normally, and the Vulkan adapter functions in its
trace confirm that it actually used the requested backend. The benchmark was
not launched on either unsupported configuration. The results are retained in
`tmp/catalog-automation/qualification74/vantage-backends76-mac-status.json`.

The corresponding Linux ARM probes completed with both OpenGL and Vulkan:
D3D10 and exact level 10_0 device creation succeed, and the maximum reported
level is 11_0. This clears the capability prerequisite for a full Vantage trial;
it is not a benchmark pass. Results and observed backend functions are retained
in `tmp/catalog-automation/qualification74/vantage-backends76-arm-status.json`.

These passes do not clear the earlier intermittent local failure: one fresh
filesystem54 playback stalled in the SystemInfo scan, with guest threads
waiting on Wine's `loader_section` owned by thread 01ec. The later untraced local
and worker trials passed without that wait. Its cause remains
unresolved, and filesystem54 remains private. The published automation pin is
still filesystem53; Vantage has not been added to Jenkins.

Two further fresh local Win64 trials with the symbolized runtime and the same
filesystem54 candidate produced one complete pass in 1,219 seconds and one
recorder timeout. The second trial passed installation and the four playback
checkpoints through graphics selection, but did not reach completed results.
A read-only copy of the recorder's cached frame showed Adobe Flash Player 10's
slow-script dialog asking whether to abort the script. No input was injected
to dismiss it. Playback exited with 2 after 1,701 seconds; the outer runner
deadline did not fire. This run logged no `loader_section` warning, so it is
not established as another instance of the earlier loader-lock wait.
Guest thread snapshots, the cached frame, a native stack minidump, and the
unattended results are retained under
`tmp/catalog-automation/qualification74/vantage-fresh76`.
Both failure states remain unresolved; later passes do not clear either one.

### Native 3DMark06 qualification

The native candidate checks seven installer checkpoints and eighteen playback
checkpoints, including four original image-quality scenes saved by 3DMark06.
Fresh Linux x64 and Mac trials with the build47 runtimes and published
filesystem53 passed on their first attempts in 454 and 479 seconds. Dedicated
`native-mesa` and `native-metal` profiles retain the original actions and UI
references and use reviewed crops from each renderer for the four scene images.
The original NVIDIA references and every original demo file remain unchanged.
Input hashes and all ordered checkpoints are retained in
`tmp/catalog-automation/qualification74/3dmark06-native75b-proof.json`.

The Intel Win32 candidate also passed a fresh install/play in 662 seconds with
the build47 runtime and filesystem53. All 25 ordered checkpoints matched on the
first attempt. Its four reviewed scene crops have the same geometry and
materials as the NVIDIA images, with small renderer-dependent pixel differences;
actions, UI references and original demo files remain unchanged. Evidence is in
`tmp/catalog-automation/qualification74/3dmark06-native75c-Win32-proof.json`.

The initial Windows ARM trial stayed at registration with an empty code field.
A read-only guest cursor/focus observer then showed that the original recorded
click at 604,616 arrived at 755,821, outside the edit rectangle
(499,606)-(703,625). Native desktop fitting shrank the hidden 1280x1024 window
to 1024x768 and applied that scale to playback input. Shift+Tab reached the
field in a separate diagnostic, but is not an accepted recording workaround.
Hidden windows now skip that automatic desktop fit. The existing
`automationInputProbe.c` reproduced the problem independently on local x64 with
`SDL_VIDEODRIVER=dummy`, `SDL_RENDER_DRIVER=software`, `-hideWindow`, and a
1280x1024 guest resolution. With the recovery-click recording described above,
the control reported `last=125,133 FAIL`; the corrected runtime reported
`last=100,100 PASS`, with both the button event and polling observed and no
stale cursor. Both recorder processes exited 111, so checking the probe's own
result was essential. On the physical Windows ARM worker, the fixed runtime
then passed all fourteen playback UI checkpoints, including registration and
scene saving. Its four generated scenes retained the NVIDIA scene geometry and
materials, with small renderer-dependent pixel differences. The private
`3dmark06-76b` candidate adds a separate `native-adreno` profile with those four
reviewed crops; all original files, actions and existing profiles are unchanged.
A fresh independent install/play passed all 25 checkpoints on its first attempt
in 598 seconds with published filesystem53 and the fixed ARM64 runtime.
Hashes and ordered checkpoints are retained in
`tmp/catalog-automation/qualification74/3dmark06-native76-WinARM64-proof.json`.

The Intel Win64 trial completed installation and saved the Proxycon scene, then
exited during Firefly after Wine reported undefined graphics state. The Windows
event and exact matching PDB resolve the native failure to `abort()` with
exception `c0000409`, parameter 7. That identifies the exit path, not its caller
or root cause; no crash dump was retained. A later fresh, isolated Win64 replay
using the exact same earlier runtime and the reviewed Intel profile passed all
25 checkpoints in 706 seconds. ProcDump was attached for unhandled exceptions
in both phases; both processes exited normally and no dump was produced.
That pass does not explain or fix the earlier abort. Evidence is retained in
`tmp/catalog-automation/qualification74/3dmark06-native76-Win64-proof.json`.
A fresh Linux ARM replay with the build48 runtime and filesystem53 passed all
25 checkpoints on its first attempt in 670 seconds. Its separate
`native-asahi` profile uses four reviewed scene crops, retaining all original
actions, UI references and demo files. The prior Mesa-reference control reached
all fourteen playback UI checkpoints and saved all four scenes, then was stopped
after its first image mismatch was reviewed; that control was not a pass.
The independent Asahi replay and its input identities are retained under
`tmp/catalog-automation/qualification74/native-arm76c-3dmark06`.
The intermittent Intel abort remains unresolved. The failed trials are not
evidence that the original demo is defective. Automation76 adds 3DMark06 only
to native coverage, as requested.

### Recording corrections: automation75

`automation75.zip` addresses build47's Links failure and the BassTour and SimCity
retries. Links holds nine short menu/wizard mouse presses for 750 ms and restores
the original keyboard timing after each release. It adds no repeated clicks;
the existing aim recovery remains. BassTour waits for the entry-form checkpoint
before Cancel. SimCity moves the cursor away before opening menus, avoiding the
tooltip that obscured the recorded menu region.

All eighteen local cases passed with published filesystem53: Win32, Win64 and
four browser targets for each corrected app. Twelve worker cases also passed
on their first attempts: both ARM browser quartets for Links and BassTour,
Links on Linux x64 and Mac, and SimCity on Win64 and WinARM64. Links' final ARM
phase totals were 451.64 seconds MTJIT, 720.36 MT, 812.03 ST and 303.10 JIT.
The native Adreno Links recording is unchanged. The SimCity test did not force
the original timing failure, so its passes are not a controlled reproduction.

The archive replaces six scripts and adds one BassTour reference crop. All
original demo files, existing reference images, other app/benchmark files and
the bundled filesystem53 pin are preserved byte-for-byte. It contains no
filesystem54 candidate or new 3DMark06/Vantage recordings. Preparation of all
47 browser apps, 188 selected browser cases, 100 changed-script reference paths,
and cache reuse passed. Qualification is embedded in
`automation/provenance/catalog75.json`; the suite remains 52 native apps plus
Cinebench (318 native cases) and 47 browser apps (188 cases).

The archive is 3,279,749,316 bytes, SHA-256
`99988340a2a28b81988acd648a2ab87b7c7d8f96ac4e1996ba6893ebe5243171`. The complete published HTTPS download was verified against this pin.
Both native and browser Jenkins runners select it. Build48 at `41bb4f529`
finished successfully in 143.3 minutes: all 318 native cases, all 188 browser
cases, and all 32 unit-test batches passed, without a failed native attempt or
browser retry. The browser targets ran on Linux x64 (84 cases), Mac (76), and
Linux ARM (28); Movies' four targets ran sequentially on ARM. The archived
case inventory and stage times were checked against the exact manifest and
archive, with no missing or unexpected cases. Evidence is in
`tmp/jenkins-movies-failure/coverage48.json`. The previously documented unrelated
intermittent issues are not declared fixed by this recording update.

### Native 3DMark06: automation76

`automation76.zip` adds native 3DMark06 automation with seven installer and
eighteen playback checkpoints, including four original image-quality scenes.
All six physical native configurations passed fresh install/play without a
retry: Intel Win32/Win64, Adreno Windows ARM64, Mesa Linux x64, Asahi Linux ARM64,
and Metal Mac ARM64. Renderer profiles preserve the original actions and use
reviewed scene crops. The hidden-window sizing fix is required on the headless
Windows ARM worker. The earlier Intel Win64 abort remains unresolved; a later
pass does not establish its cause or guarantee it cannot recur.

The archive adds only the new app and its qualification records. Every previous
app, benchmark, reference image and filesystem53 pin is preserved byte-for-byte.
The suite now has 53 native apps plus Cinebench (324 cases). Browser coverage
remains 47 apps and 188 cases; 3DMark06 is explicitly native-only. Full archive
preparation, browser exclusion, cache reuse, 175 native reference paths, and the
complete published HTTPS download were verified before updating either runner.

The archive is 3,893,108,301 bytes, SHA-256
`64d1435a1517000782d661f184a891beda530b6fab2f3a34dd030f73fab7675d`. Qualification is embedded in
`automation/provenance/catalog76.json`. Full Jenkins verification follows this
pin update; the private filesystem54 and texgen80 experiments are not included.

Build49 exposed a native concurrency limit on the 16 GiB Linux ARM worker.
3DMark06's first playback exited 137 after 75.52 seconds. The kernel journal at
2026-12-03 23:30:41 UTC records a global OOM kill of Boxedwine with about 3.8 GiB
of anonymous resident memory. Five native apps were scheduled concurrently;
the subsequent snapshot showed swap exhausted while 3DMark05, the 3DMark06
retry and three other apps ran. A second Boxedwine OOM kill followed at 23:35:37
UTC. The isolated 3DMark06 qualification had passed.
Jenkins now passes `-exclusive-tests 3dmark06` to the ARM native runner. Its fair
permit reservation prevents other apps from overlapping that complete test,
including retries, while retaining normal concurrency elsewhere. This does not
change the browser schedule or the archive. The runner regression suite passed,
including simultaneous ordinary children, exclusive execution through a retry,
and invalid-option rejection before child launch. A full CI verification is pending.

### Windows cleanup after a cancelled build

Build50's Windows ARM64 setup failed before running tests because build49's
Java automation runner survived cancellation. It was still launching emulators
while the next build removed and extracted `automation/`; the console recorded
locked installer resources and scripts. The surviving runner's creation time
was 2026-12-03 23:29:38 UTC, before build50, and its later MechWarrior3 child was
observed at 00:12 UTC. Both confirmed old processes were stopped.

Both Windows automation stages now stop workspace-owned runners and emulators
before setup and in their `always` cleanup. Selection checks the parsed command
arguments, exact filesystem and runtime paths, and the process creation time;
it does not terminate other copies of Boxedwine or Java. Setup removes the old
automation directory with checked PowerShell paths and stops on a deletion
failure. Linked directories are rejected. Diagnostics are still archived if
the final cleanup reports an error.

`powershell -NoProfile -File tools/jenkins/test-stop-windows-automation.ps1`
passed on local Windows x64 and the Windows ARM64 worker. Real child processes
held files open during the test: the matching runner and emulator stopped and
released the locks, while the neighboring workspace and manual executable
survived. Directory isolation, repeated cleanup, and junction rejection also
passed. This addresses cancellation cleanup; it does not establish a cause for
the separately recorded Cinebench exception or Win64 3DMark06 abort.

### automation77: native transition recovery

Build 51 exhausted all three Movies attempts on the Mac at the Lionhead intro.
It also retried MechWarrior3 at the mission-results menu and vkQuake at its
captured portal image. Build 50's Descent3 retry had reached the final main menu
but missed its quit key. The recordings now handle those specific transitions:

* Movies' shared Asahi profile skips the intro with a 500 ms Escape press,
  repeated while awaiting the existing main-menu checkpoint. This uses the
  same input already recorded for Intel and NVIDIA, restoring 100 ms presses
  once the menu matches.
* MechWarrior3's Asahi profile uses the published Adreno cursor-reset and exit
  sequence after mission results. The game retains relative cursor movement
  after gameplay, so a click at the visible button's coordinates alone did
  not reach it. All existing image checkpoints remain.
* Descent3's Metal profile holds Q for 500 ms and retries it while awaiting the
  existing demo-end image. The retry stops as soon as that image matches.
* vkQuake's Metal portal reference is an exact 180x220 crop of the previous
  230x220 image. The failed capture differed at the right column beside the
  torch. The central portal and unchanged upper-arch checkpoint both matched.
  The original comparison reported 907 differing pixels; the crop reports
  zero using the unchanged recorder matcher. Black and shifted-camera controls
  still fail, with 33,956 and 4,688 differing pixels respectively.

The affected profiles passed 12 fresh native runs with 174 image checkpoints:
Movies and MechWarrior3 each ran twice on both the Mac and ARM Linux workers;
Descent3 and vkQuake each ran twice on the Mac. MechWarrior3's second run on
each worker omitted the first results-menu exit click, and Descent3's second
run omitted the initial Q. Their conditional recovery inputs were observed
before the required next image matched. Descent3 includes all three phases,
including its registry-import phase with no image checks.

The archive preserves all original demo files, all browser recordings, and all
reference images except the exact vkQuake crop. It includes the current tested
Java runner; skipped-test diagnostics identify the executable so Win32 and
Win64 results can be distinguished. The filesystem remains at revision 53.
Full-archive browser preparation passed for 47 apps and 188 target combinations,
including reuse of the verified cache. Native coverage remains 53 apps plus
Cinebench, or 324 cases. Jenkins build 52 subsequently passed all 324 native
cases, 188 browser cases, and 32 JIT batches in 147.5 minutes. All browser cases
passed on their first attempt; native F22 and Cities in Motion each needed a
second attempt. The coverage audit found no missing or unexpected cases and
confirmed Movies' four browser targets ran sequentially on ARM Linux.

This recording release does not resolve the earlier F16 host access violation,
Intel Win64 3DMark06 abort, or Linux Cinebench guest debug trap. Their diagnostics
are retained, and the next full run will capture full host dumps for F16 and
Win64 3DMark06 if either exception recurs.

### automation78: Cities in Motion Start recovery

Build 52's first Windows ARM64 Cities in Motion attempt stayed at the tutorial
briefing after the recorded Start click. Its second attempt passed. The Adreno
recording now resets the relative cursor at a corner, positions it over Start,
and holds the button for 500 ms. While waiting for the existing world checkpoint,
it repeats that click every five seconds. Recovery stops when the world matches,
and the original 300 ms button duration is restored.

The first private ARM trial successfully entered the world but exposed a separate
reference mismatch: three pixels along the lower building facade differed in
three captured frames. The world reference is now an exact 345x72 top crop of
the previously published Adreno image at screen coordinates 259,78. The unchanged
recorder matcher reports zero differences in that crop. Black, briefing-screen,
and two-pixel-shift controls still fail with 24,588, 21,743, and 9,428 differing
pixels respectively. No newly rendered image was accepted as a reference.

Two fresh Windows ARM64 runs using build 52's runtime and filesystem 53 passed
all 16 installer and playback checkpoints in 267.17 and 273.54 seconds. The
second run displaced the cursor and omitted the initial Start click; one
conditional recovery click opened the world. Each used a single-attempt runner,
so neither success came from reinstalling and retrying the application. Local
NVIDIA diagnostic runs also verified normal and forced cursor recovery.

Only the Adreno playback script and cropped world reference change in this
archive. All original demo files, other profiles, browser recordings, the Java
runner, and filesystem metadata are byte-identical to automation77. Full-archive
preparation and verified cache reuse passed for all 47 browser apps and 188
target combinations. Native coverage remains 53 apps plus Cinebench, or 324
cases. Full Jenkins verification of automation78 is pending.

Jenkins 55's first Windows ARM64 attempt reached the world but timed out at
`world-3d.png` after repeated recovery clicks. Its retained full frame shows a
different camera view: the reference crop contains the building facade, while
the failed crop contains its roof. This is more than a color or edge-pixel
difference. The same department-store view occurred in build 54's first
attempt, before the recorder cursor coordinates became atomic; build 54's
second attempt instead stayed at the briefing. The atomic publication fix
therefore does not resolve this interaction. Its cause remains unresolved.
Evidence is retained under
`tmp/catalog-automation/qualification74/ci55-citiesinmotion-winarm64-attempt1`.

Build 52 also retried F22 on Win32 after reaching a black screen while returning
from flight to the post-mission briefing. Its second attempt passed. The failed
images and logs are retained; this is not yet attributed to a demo defect or
treated as resolved.

Six fresh isolated Win32 F22 runs and nine concurrent copies of the unchanged
recording subsequently passed all 165 image checks. The concurrent trial used
the same nine-process pool size as the failed Jenkins attempt, although the
other eight applications in Jenkins were different. Raw phase results and
original-file hashes were audited independently. The diagnostic PowerShell
wrapper initially grouped its Hashtable rows under an empty key and reported
failure despite all 18 concurrent phases passing; explicit key grouping and
the raw-result audit identified that reporting error. These controls did not
reproduce or establish a fix for the original stall.

### automation80: stop Cities Start recovery at the game toolbar

All three Windows ARM64 Cities in Motion attempts in build 55 timed out at the
world checkpoint. Read-only frame sampling of the third attempt showed the game
toolbar appearing while the tutorial briefing faded, before the first repeated
Start click. The original recording continued clicking until the fully colored
world image matched. A local control that deliberately kept clicking after Start
did not reproduce the changed camera view, so the cause of that view is still
unproven.

The Adreno recording now waits for an additional 60x18 toolbar image at 305,11,
then disables Start recovery before waiting for the existing world checkpoint.
The toolbar crop matches the earliest sampled game frame and the local NVIDIA
control; the briefing and black-screen controls fail. The original colored
world reference and every subsequent checkpoint remain required and unchanged.

Seven fresh Windows ARM64 runs passed on their first attempt with build 55's
runtime and filesystem 54. Two serial runs took 267.50 and 270.49 seconds. Five
concurrent runs, matching the worker's five-process native pool, took 358.82
seconds together. One serial and one concurrent control omitted the initial
Start click: each recovered with one click before the toolbar checkpoint and
none afterward. These runs verified 119 installer and playback checkpoints.
Two local NVIDIA diagnostic controls also passed all 18 playback checkpoints.

The concurrent diagnostic wrapper initially reported failure because PowerShell
`Group-Object app` grouped its Hashtable rows under an empty property. The raw
phase results, ordered image matches, actual scripts and reference hashes were
independently verified, and explicit key grouping confirmed five completed apps.
The original false report is retained alongside the separate qualification proof.
Evidence is under `tmp/catalog-automation/qualification74/cities-toolbar109` and
`tmp/catalog-automation/qualification74/cities-load110`.

Only the Adreno playback script and the new toolbar image change in the archive.
Every original demo, existing reference image, other profile, browser recording,
Java runner and filesystem pin is preserved. Full-archive preparation and cache
reuse passed for 51 browser apps and 202 enabled target combinations; native
coverage remains 58 apps plus Cinebench. All 2,726 native screenshot references
resolve. Windows bsdtar and WSL Info-ZIP both extracted a member beyond the
4 GiB boundary. Full Jenkins verification of automation80 remains pending.

### Build 55 Windows ARM64 RCT shutdown panic

The first `rtc2` playback attempt passed all five image checkpoints, then aborted
with `KMemory::performOnMemory failed to get ram` during shutdown. Its second
attempt passed. This message does not establish an out-of-memory condition:
invalid mappings and access permissions can also make `getRamPtr` return null.

A private build adds address, page flags, guest registers and a host backtrace
only on that fatal path. Nine concurrent fresh x64 runs and five concurrent
fresh ARM64 runs with the original recordings and filesystem 53 passed all
140 installer/playback checkpoints without reproducing the panic. This is
diagnostic coverage, not a fix. The private binaries and raw evidence are under
`tmp/catalog-automation/qualification74/memory-panic109`, `rct-memory109-local`
and `rct-memory111-arm`; the diagnostic code is not included in this release.

### Guest-memory access flag regression qualification

The pending kernel correction fixes the access direction passed to
`KMemory::performOnMemory`: generic object reads write guest memory, while
generic object writes and memory comparisons read guest memory. The independent
regressions cover an eventfd write from a protected read-only page, an eventfd
read that must preserve a cloned process's private mapping, and a comparison
spanning two read-only pages. These tests establish the access bugs independently;
they do not establish the cause of the earlier RCT shutdown panic.

The existing Win32 and x64 focused/full-fast receipts match the current source
hashes. On December 4, the three regressions also passed on physical Windows
ARM64 with normal linear memory, `-disableLinearMemory`, and `-safe-memory`.
The full ARM64 fast suite passed with two workers in 121 seconds. The first
PowerShell wrapper stopped when an expected malformed-UDF test diagnostic was
written to stderr; the corrected wrapper captures stdout/stderr separately and
requires both exit zero and the zero-failure summary.

Fresh Emscripten ST, MT, ST JIT, and MT JIT builds passed all three regressions
in isolated headless Firefox profiles. Evidence, runtime/source hashes, and
the prior native receipts are collected in
`tmp/catalog-automation/qualification74/memory-access112/qualification113.json`.
Application trials with the corrected runtime are separate from these tests.

Two fresh Windows ARM64 Cities trials with that corrected runtime subsequently
passed in 325.83 and 329.78 seconds, covering 34 ordered checkpoints. Normal
playback required no recovery clicks; the deliberately missed Start click
recovered once before `game-toolbar.png`, with no recovery clicks afterward.
Executed scripts and reference bytes were checked against the qualified assets.
These combined runtime/recording receipts are under
`tmp/catalog-automation/qualification74/memory-access112/cities113/qualification115.json`.

Two fresh Windows ARM64 Force Commander trials with the corrected runtime also
passed all three phases in 913.60 and 910.11 seconds. Each passed 12 installer
and 12 playback checkpoints. Normal playback required no Continue recovery;
the omitted-Continue control recovered once before `world-ready.png`, with
none afterward. The original full paused-world reference and all later gates
remain required. The candidate changes only the Adreno playback script and
adds the readiness crop; the NVIDIA recording is unchanged in these assets.
Executed scripts and images match the staged hashes. Evidence is under
`tmp/catalog-automation/qualification74/memory-access112/force114/qualification115.json`.
These passes do not establish a cause or fix for the earlier guest page fault.

### Build 56 Vantage Win32 crash evidence

On the Intel Windows worker, Vantage's first Win32 playback attempt reported
`System Info scan failed` and Wine loader-lock waits. The second attempt reached
the graphics-only run, then exited with `0xc0000005`. Windows Error Reporting
and the retained minidump identify `igxelpicd32.dll` version 31.0.101.4502 at
offset `0x96d47` as the fault location.

The executable, dump, and PDB CodeView identities match. The frame-pointer chain
passes through the Intel driver, `opengl32.dll`, `glcommon_glGetTexImage`, and
`jitRunOpenGL`. The call requests level zero of a 1280x1024 2D depth texture as
`GL_DEPTH_COMPONENT` / `GL_FLOAT`; the marshaled span is 0x500000 bytes. The
destination passed to OpenGL is `0x8f68c020`, whereas the failed driver write is
to `0x050e0110`. This establishes the crash path, not its root cause, and does
not justify changing the pixel span or ignoring this failure. No driver or
rendering workaround was applied. Evidence, symbols, and the raw dump are under
`tmp/catalog-automation/qualification74/ci56-113/windows133`.

Linux ARM Vantage's first two attempts timed out at 1800 seconds. Their last
matched gate was `graphics-only.png`; the retained first frame shows the
Jane Nash loading screen at `Creating shaders`. During the third attempt, two
threads had accumulated about 15 and 13 minutes of CPU time. A 1.44-second
debugger capture found the first repeatedly executing guest `sched_yield` and
the second inside `nir_opt_copy_prop_impl` / `agx_optimize_loop_nir` /
`agx_compile_shader_nir` in `libgallium-26.2.4.so`. The debugger detached normally.
This identifies a prolonged shader-compilation path; it does not establish an
infinite loop or justify increasing the timeout. The screenshot and host
backtrace are retained under `tmp/catalog-automation/qualification74/ci56-113/arm-vantage`.

### Build 56 Linux browser 3DMark03 reference qualification

The Linux x64 browser failed the existing Wings image with one flagged pixel.
A private Linux profile passed Wings, then rejected Nature with 69 scattered
edge pixels out of 91,000. Inspection of the full Nature frame and paired crops
found the same scene, geometry, water, rocks, and foliage. The candidate keeps
the original profile and adds `webgl-linux-x64`, using exact full-size renderer
crops for these two images. All actions, thresholds, other references, and
original application files remain unchanged.

Fresh single-attempt ST and ST JIT trials each passed ten installer and ten
playback checkpoints with build 56's runtime and filesystem 54. ST took 345.73
seconds to install and 447.91 seconds to play; JIT took 260.22 and 253.24 seconds.
Both phases returned 111 in each target, with no browser or filesystem-sync
errors, and the complete ordered checkpoint lists match the scripts.

An earlier private ST attempt faulted in the guest before its first checkpoint
and remained at the splash screen. The later reference qualification does not
establish a fix for that separate startup failure. Raw results and the proposed
profile patch are under `tmp/catalog-automation/qualification74/ci56-113/3dmark03-webgl115`;
the rejected frames are under `3dmark03-env114`. The proposed manifest override
is `app_settings.3dmark03.profiles.linux-x86_64 = webgl-linux-x64`. It has not
been applied to the repository because the pinned published archive does not
contain that profile. Nothing was published during this investigation.

A scoped preparation check rebuilt the proposed 3DMark03 overlay from the
native archive layout. All 178 member contents and both launch commands match
the live qualified overlay; verified cache reuse passed. Profile selection was
checked for Linux x64, Linux ARM64, Windows, and macOS: only Linux x64 selects
the new profile. This was a one-app preparation check, not another full-suite
runtime pass. Its receipt is in `3dmark03-webgl115/preflight/result.json`.

### Build 56 Asahi 3DMark2001 reference qualification

All three Linux ARM attempts rejected `quality2.png` with byte-identical failed
crops. The existing four Asahi quality references were copied from NVIDIA.
Full-frame and crop inspection found matching scene geometry and materials;
the candidate uses the exact Asahi-generated crops with the original dimensions,
actions, thresholds, and original demo files. Only four Asahi PNGs change.

After the native CI suite released the worker, a fresh single-attempt install
and playback passed all seven installer and eleven playback checkpoints.
Installation took 158.20 seconds and playback 225.14 seconds; both returned 111
with script completion and no timeout. Executed scripts and images match the
candidate archive, using build 56's runtime and filesystem 54. Raw evidence and
the independent audit are under
`tmp/catalog-automation/qualification74/ci56-113/3dmark2001-arm/qualification115.json`.

The small unpublished patch under `ci56-113/qualified-fixes115` combines the
qualified Cities/Force Adreno changes, Asahi 3DMark2001 references, and Linux x64
browser 3DMark03 profile. It contains 30 changed/new asset members and embedded
qualification receipts. It must be applied to the pinned automation79 archive
and packaged as a new complete archive before changing the repository pin or
Linux browser profile override. Original application files are preserved. The
full combined Jenkins run is still pending; no archive was published here.

### automation81: qualified fixes and LAN distribution

Automation81 combines the qualified Cities and Force Commander Adreno recovery
changes, four Asahi 3DMark2001 reference images, and the Linux x64 browser
3DMark03 profile described above. The Linux x64 browser override now selects
`webgl-linux-x64`. Vantage's 76 archive members are removed. All 14,738 retained
members match automation79 byte-for-byte; the 30 qualified changed/new asset
members and new provenance records are applied separately. Original
application files for all retained demos, the runner, and filesystem pin are
unchanged.

The archive contains 4,233,863,888 bytes with SHA-256
`11c2ce015528e3825c9c2d8cb98f5681654df678a4ea6a59cab47496d3b6efad`.
Full preparation and cache reuse pass for 51 browser apps and 202 target cases;
all 2,687 native screenshot references resolve. The prepared Linux 3DMark03
overlay matches all 178 member hashes and both launches from its live qualified
run. Windows bsdtar and WSL Info-ZIP extract the final provenance member.
The pipeline harness and all 27 browser automation harness tests pass.

The archive is served from `/automation/automation81.zip` on 192.168.48.93.
HTTP range and checksum-sidecar checks pass from Linux x64, Linux ARM64, macOS,
Windows Intel, and Windows ARM64. The retained release evidence is under
`tmp/catalog-automation/release81-draft`. A full HTTP download also matches the
pinned size and SHA-256. Full combined runtime validation is
the next Jenkins run. Build 56's additional browser 3DMark2001 and F-22 MT JIT
failures are retained for follow-up; these targeted fixes do not establish
their resolution.

### Build 59 follow-up: 3DMark2001 references and Movies contention

Browser 3DMark2001 now selects `webgl-linux-x64` on Linux x86_64 and
`webgl-metal` on macOS ARM64. Each new profile copies the existing `webgl`
recording and changes only `quality1.png`, `quality3.png`, and `quality4.png`.
Full generated frames and the exact original-sized crops were reviewed before
acceptance. Scene geometry and materials match; the differences are small
renderer-specific pixel groups. All actions, crop dimensions, thresholds,
quality2, original application files, and existing profiles are preserved.
Fresh installs and playback passed all 18 ordered checkpoints in ST, MT, JIT,
and MTJIT on both workers, using build 59's frozen runtimes and original
harness. Every phase exited 111 on its first attempt without browser or sync
errors. The independent audit and raw evidence are retained under
`tmp/catalog-automation/qualification74/fixes120`.

Movies ST passed twice alone on Linux x64 in 271.36 and 307.03 seconds with
inputs identical to build 59. A control starting 15 cases passed in 779.17
seconds as its cohort drained; it did not reproduce the timeout. Build 59
had sustained 13-15 active cases during all three failed attempts. This
supports contention as a contributor, without proving the stall's cause.
The manifest therefore limits the worker to four browser cases while Movies
ST runs. Other targets and workers retain their CPU/RAM capacity, and the
normal limit returns after the constrained case finishes. Jenkins still
reserves one executor per machine.

Two fresh capped ST trials passed on each worker alongside MT and a two-lane
3DMark2001 pool: Linux 399.21/320.43 seconds, Mac 389.89/328.03 seconds.
All eight ordered Movies checkpoints and the MT companions passed on the
first attempt, with unchanged recordings and deadlines. An earlier Mac
transport interruption is retained separately and excluded from these trials.
The dispatcher tests cover draining, checkpoint persistence, independent
worker progress, capacity restoration, and invalid limits. All 15 pipeline
scenarios pass both standalone and under Jenkins's default sandbox; the old
dispatcher fails the new concurrency regression test.

Automation82 packages the two new profiles as 38 additional members and
preserves all 14,777 automation81 members, moving its validation report into
provenance. Vantage remains excluded. It is served from
`http://192.168.48.93/automation/automation82.zip`, with 4,234,460,731 bytes and
SHA-256 `5a5202ca41f2b160dacde07e927e82d7a69ba47cb67e9649068eca4f4e303ef9`.
Full preparation and cache verification pass for 51 browser apps/202 cases;
all 2,723 screenshot references resolve. The prepared 3DMark2001 overlay
contains every qualified Linux and Mac member unchanged, and all other app
overlays match automation81. Profile selection, Windows bsdtar and WSL
Info-ZIP extraction, the complete HTTP download checksum, and range/sidecar
checks from all five workers pass. Release evidence is retained under
`tmp/catalog-automation/release82-draft`. The new combined Jenkins run remains
pending; the scoped qualification above does not claim a complete CI pass.

### Release 26R2 Asahi 3DMark03 references

Release `26R2` build 1 failed the ST browser case on the Linux ARM64 worker.
All three attempts produced the same Wings frame with one flagged pixel against
the generic `webgl` reference. A private Asahi profile passed Wings, then found
63 flagged pixels in Nature. Inspection of the full frame and paired crops
showed the expected scene with differences around fine edges in the water,
rocks and foliage.

Automation97 adds `3dmark03/profiles/webgl-asahi`, selected only by the browser
manifest's `linux-aarch64` mapping. It copies the generic profile verbatim except
for the two exact renderer captures: Wings remains 430x190 at (145,386), and
Nature remains 350x260 at (350,360). Script actions, timeouts, comparison
thresholds, other profiles and original application files are preserved.

The exact release-build runtimes and harness passed complete fresh installation
and playback on `192.168.48.193`. JIT took 279.22 seconds to install and 289.67
seconds to play; the successful ST replay took 571.86 and 812.31 seconds.
Each target passed all ten installer and ten ordered playback checkpoints,
returned 111 in both phases, and reported no browser or filesystem-sync errors.
One earlier ST trial timed out at the splash screen before its first playback
checkpoint. A fresh replay with identical inputs passed; the reference changes
do not fix or explain that separate intermittent startup stall.

Packaging preserves the contents of all 14,899 automation96 members, moving its
validation report into provenance. It adds 22 profile members and the new
qualification/validation records. The scoped preparation check rebuilt all 222
3DMark03 overlay members and both launch commands exactly, verified cache reuse,
and confirmed that other platforms retain their existing profiles. This is not
a new full-suite Jenkins run. Qualification evidence is retained under
`tmp/ci-release26r2-1-investigation`; the archive includes
`automation/provenance/release97.json`.

Archive size and SHA-256 are pinned in
[`emscripten-automation.json`](emscripten-automation.json). The complete served
HTTP download was checked against that pin before staging the release changes.
