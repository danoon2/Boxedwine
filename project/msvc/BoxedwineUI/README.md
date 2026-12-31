# Native Windows UI

A WPF desktop frontend for Boxedwine, using the same workflows and saved-app
format as the native Mac frontend. It uses Windows controls, native window chrome,
file/folder pickers, keyboard navigation, drag and drop, and .NET's Fluent theme.
Settings supports the Windows appearance setting, Light, and Dark, with live
changes across open windows. When Windows has no saved app color preference,
the UI defaults to Light. System high-contrast colors are respected.

App Settings → General includes an ordered CD-ROM image list. Add one or several
ISO/CUE images, drag rows to reorder them (or use Alt+Up/Down or the row's context
menu), and remove references without deleting the files. The first image is
inserted at launch; Ctrl+Shift+F12 cycles discs and the in-app status bar can also
choose an image at runtime. Saved image paths apply to app, installer, and alternate
program launches. Backups preserve the references; external image files stay in
their original locations. Missing files are reported at launch and can still be
removed in settings. The dialog fits its content once when opened, up to 90% of
the current monitor's work area, and scrolls without resizing as images are added.

App Settings includes a per-app mouse sensitivity slider (25%–400%, with 100%
normal and a Reset button). It adjusts hidden, captured cursor movement after a
game recenters the pointer, including games using cursor-position polling.
Changes apply on the next launch. Ordinary visible pointer movement and
programmatic cursor warps are unchanged; `-forceRelativeMouse` input is excluded.
The setting is saved in the existing `boxedwineArguments` list as
`-rel_mouse_sensitivity` plus a percentage, so backups retain it. Existing or pasted
values from 1%–1000% expand the slider's range; legacy 0 means 100%. This option is
hidden from Advanced. Complete pasted values transfer to the General slider;
typed values transfer when leaving the field or saving. This requires an engine built with the
sensitivity implementation; older engines parse the option but ignore it.

## Build and run

Drop an ISO or CUE image onto the library to install from disc, or choose one
through Add to Library. Several images dropped together become one app's ordered
CD-ROM list. Review the name and disc order, then choose Install or Browse disc.
Install mounts the first disc and runs its `autorun.inf` `open` (or `shellexecute`)
entry. Missing, malformed, or unavailable autorun targets fall back to Wine
Explorer at the CD-ROM drive. No installer-name guessing is performed.
The same action is available later through Run Installer Again. Ordinary app
launches and disc swaps do not run autorun. Images stay in their original
locations, and CUE track files must remain available. The list and installation
mode are saved in app settings and backups; external image contents are not
copied into backups. The native engine exposes this explicit startup behavior
as `-cdromInstall` with `-cdrom` images and no guest command.

Install the .NET 10 SDK and Visual Studio's C++ desktop build tools. The complete
x64 build was verified with Visual Studio 18 Community. The UI has no NuGet package
dependencies. Running a framework-dependent build requires the .NET 10 **Desktop**
Runtime, which is also included with the SDK on this development machine.

From the repository root, in PowerShell:

```powershell
./project/msvc/BoxedwineUI/build.ps1 -BuildRuntime -Test
./project/msvc/BoxedwineUI/bin/Release/net10.0-windows/Boxedwine.exe
```

`build.ps1` verifies the demo catalog against `resources/demo-catalog.lock.json`.
An already verified download works offline. `-SkipCatalog` skips catalog preparation;
if no catalog was previously built, the Demos page offers Download Catalog.
Wine itself is downloaded when needed.

Settings → Graphics selects the default OpenGL implementation. App Settings →
Advanced can inherit that setting or override it. x64 starts with Native; Arm64
starts with Mesa LLVMpipe, matching the legacy Arm default. Newly installed demos
always inherit the global OpenGL setting, including recipes that recommend Native.
Existing apps retain their saved settings. Both targets
offer Native, LLVMpipe and Direct3D 12; x64 also offers Vulkan/Zink. Wine's GLX/EGL
interface and GDI/OpenGL renderer remain separate settings.

Mesa downloads on the first launch that needs it, using the legacy packages
(x64 25.0.0, Arm64 26.0.3). Downloads are pinned by size and SHA-256, extracted
into a temporary folder and published only after validation. One package per
architecture/version is shared under the library's `OpenGL` folder; it is not
bundled in releases or app backups. A canceled or failed download leaves the
selection saved for retry. The selected engine's PE architecture determines the
package, including when using an x64 engine on Arm Windows. Unsupported saved
choices stay visible and produce an actionable launch error. Driver environment
variables are set only on the child process, including Wine preparation,
installers and alternate programs. Per-app choices are included in backups.

The shared native UI catalog on master pins Wine 11.0 filesystem 76 at
`/v2/76/`. Archives and validation records are in `tmp/filesystem-v76-release`.
Revision 76 reduces time zone lookups during Wine startup.
Existing apps retain their selected Wine package.

Joystick and gamepad input still requires an engine with controller support.
The package retains the OSS sample rate fix, the F-22 Raptor MIDI fix, the System Shock 2
intro fix and the Diablo II, The Real Deal and SimTower window fixes.
It requires the engine's XQueryTree and sibling-relative ConfigureWindow support
from `17fe782f4`, in addition to the earlier mapping and pointer-grab fixes.
The package preserves the DirectSound8, captured-cursor, installer-dialog and
flood-fill fixes, initialized prefixes, Vulkan configuration and separate WebGL
DLLs. With a single catalog
entry, Add App shows the package as text, built-in apps select it automatically,
and version selection, ZIP import and trial-copy controls and guidance are hidden.
Settings still offers setup of the supported package when needed. Existing apps
retain their pinned package records. The shared native catalog lives in the Mac
UI's `Resources/WindowsSupport/packages.json`; add a validated future package
to that catalog and verify package selection in each UI before release.

The native runtime is built separately as `BoxedwineEngine.exe`, with intermediate
files in `artifacts/runtime-obj` and output in `artifacts/runtime`. The script copies
it into the UI's `Runtime` folder. The existing emulator solution/configurations
retain their existing default frontend. Native mode disables frontend initialization
and uses a stdin quit command and parent lifetime tracking. Normal native shutdown
returns zero instead of the legacy recorder's no-playback status.

For UI development, open `BoxedwineUI.sln` and set **BoxedwineUI** as the startup
project. Build the runtime once with the script. `-Configuration Debug` builds debug
versions; `-Platform ARM64` selects the emulator's ARM64 configuration. ARM64
packages have been cross-built and checked; execution on ARM64 hardware remains
unverified here. An existing native runtime can be
supplied with `-Emulator C:\path\BoxedwineEngine.exe`.

## Jenkins release packages

Jenkins keeps the existing combined `build-<number>.zip` and its Windows folders:

```text
Win32/Boxedwine.exe                    Existing 32-bit frontend
Win32/Boxedwine_console.exe            Existing command-line build
Win64/Boxedwine.exe                    Native x64 Windows UI
Win64/Runtime/BoxedwineEngine.exe       UI-owned x64 emulator
Win64/Boxedwine_console.exe            Command-line/recorder build
WinARM64/Boxedwine.exe                  Native ARM64 Windows UI
WinARM64/Runtime/BoxedwineEngine.exe    UI-owned ARM64 emulator
WinARM64/Boxedwine_console.exe         Command-line/recorder build
```

The two new UI folders include the catalog, icons, licenses and native emulator.
They require an installed [.NET 10 Desktop Runtime](https://dotnet.microsoft.com/en-us/download/dotnet/10.0):
Windows x64 for Win64, or Windows Arm64 for WinARM64. If it is missing, the native
`Boxedwine.exe` launcher displays Microsoft's download prompt before any managed
code runs. Install the matching Desktop Runtime and reopen Boxedwine. The SDK is
not required; the plain .NET Runtime alone does not include WPF. A matching
installation is shared with other apps instead of bundled in each download.

Extract the archive and run the appropriate `Boxedwine.exe`; keep each complete
folder together. The `Runtime` folder contains the Boxedwine emulator, not .NET.
Wine is downloaded on demand. The Win32 frontend and console builds do not need
.NET. The existing Linux, Mac and Web outputs remain in the combined archive.

The `windows` and `windowsARM64` workers need Visual Studio C++ tools for their
targets and access to Microsoft's .NET downloads and NuGet.org. Before compiling
the native UI targets, the packaging helper checks PATH, `DOTNET_ROOT` settings,
and standard installation directories for .NET SDK 10.0.302 matching the worker's
architecture. It also checks the workspace cache. If none qualifies, it uses
Microsoft's `dotnet-install.ps1` to download that SDK into
`.tools/dotnet/10.0.302/<worker-architecture>` at the repository root.
The UI's `global.json` pins the SDK used by builds, including on workers with
newer SDKs installed alongside it. The helper sets `PATH` and `DOTNET_ROOT`
to the selected installation only for the build process, requires no administrator
rights, and keeps the SDK out of the release ZIP. Win32 packaging does not need it.
NuGet.org supplies architecture-specific apphost packs.
Run the SDK discovery regression checks without downloads using
`powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/jenkins/test-ensure-dotnet.ps1`
from the repository root.
MSBuild/editbin are discovered from `PATH` or Visual Studio;
the packaging helper also accepts explicit `-MSBuildPath` and `-EditbinPath`.

Run the same packaging steps locally from the repository root:

```powershell
./tools/jenkins/build-windows.ps1 -Platform Win32
./tools/jenkins/build-windows.ps1 -Platform x64
./tools/jenkins/build-windows.ps1 -Platform ARM64
```

Each invocation cleans only its own folder beneath `project/msvc/Deploy`, builds
the target, and checks executable architecture, console/GUI subsystem, the .NET 10
Desktop Runtime requirement, absence of bundled runtime DLLs, and catalog presence
before Jenkins stashes it. The 64-bit targets also
run the core tests. Jenkins automation invokes `Boxedwine_console.exe`, preserving
the recorder's command-line, stdin and exit-code behavior independently of the UI.

For a framework-dependent UI release outside the Jenkins layout:

```powershell
./project/msvc/BoxedwineUI/build.ps1 -BuildRuntime -Publish -Platform x64
./project/msvc/BoxedwineUI/build.ps1 -BuildRuntime -Publish -Platform ARM64
```

Outputs default to `artifacts/publish/win-x64/Release` and
`artifacts/publish/win-arm64/Release` beneath this project; `-OutputDirectory`
overrides the destination. Publishing rejects folders containing an old bundled
.NET runtime: remove that previous publish output or select a clean folder.
`NuGet.Publish.Config` enables apphost-pack restores only for publishing; ordinary
development builds still use the offline config.

The launcher uses only `Runtime/BoxedwineEngine.exe` beneath its own directory.
It does not search adjacent executables or development outputs, and old saved
engine preferences are ignored. A missing engine produces an error with the
expected path. Build with `-BuildRuntime`, or package an engine with `-Emulator`.

For an isolated development library:

```powershell
./project/msvc/BoxedwineUI/bin/Release/net10.0-windows/Boxedwine.exe --library C:\Boxedwine\tmp\my-test-library --theme Dark
```

`--emulator C:\path\BoxedwineEngine.exe` overrides the engine for that UI process
only and is never saved, even when other settings change. An invalid override
fails rather than falling back to the bundled engine. Launch logs record the
resolved engine path. The library can also be
selected through `BOXEDWINE_LIBRARY_DIRECTORY`. The normal library is
`%LOCALAPPDATA%\Boxedwine`. The library location in Help opens that folder in
File Explorer, or the selected library folder when an override is used.

## Workflows

| Mac workflow | Windows UI |
| --- | --- |
| App library, recent apps, search | Library sidebar, searchable app cards, details pane |
| Add app | Single installer, complete installer folder, or portable app folder; file drop supported |
| Choose program after setup | Program picker, with setup/maintenance tools marked; queued if another operation is active |
| Demos | Shared pinned catalog and icons, Wine versions, typed display/compatibility options |
| Notepad and Minesweeper | Sidebar and Help menu; each has a private Windows environment |
| App settings | Name, program, window size, full screen, Windows version, custom icon, renderer/backend and arguments |
| Run another program | Wine Tools, installed executable or external EXE/MSI; external folder is mounted directly after confirmation |
| Wine versions | Download/import/verify default support; package pinned per app; independent trial copies |
| Backup and restore | `.boxedwinebackup` folders with manifest, file hashes, app settings and embedded Wine snapshot |
| Remove/restore/delete | Removed Apps, permanent deletion, delete all, optional immediate deletion policy |
| Unfinished work | Journaled app imports, restores, trials and backup exports; checked before completing or discarding |
| Troubleshooting | Program chooser, rerun installer, Wine trial, live logs, export logs, storage/files |
| Help and licenses | In-app help, keyboard shortcuts, GPL and Wine icon license text |

The Mac App Store tip/purchase interface is platform-specific and is not included.
Keyboard shortcuts follow Windows conventions and are listed in Help and menus.

Select an app → **Run Another Program… → Wine Tools** for Wine Configuration,
Registry Editor, Command Prompt, Wine Explorer, Add/Remove Programs, Wine Internet
Explorer, or Notepad. Search accepts both display names and commands such as
`winecfg` and `regedit`. Tools use the selected app’s Wine package and Windows
environment, including its saved Boxedwine options and discs. They are available
even before a main executable is selected and do not change that selection or
receive its app arguments or demo-specific launch options.
Wine edits persist in that environment. The native App Settings controls still
show saved launcher choices; automatic readback after a tool exits is currently
implemented only by the Linux UI.

## Data and process behavior

- Library JSON uses Mac-compatible field names, UUIDs, base64 PNGs, and Swift's
  2001 date epoch. Versions 1–15 are accepted. Writes use version 13, version
  14 for installer Windows versions or version 15 for [filesystem rollback](../../../docs/Filesystem.md#update-an-installed-apps-filesystem).
- Apps have private `Applications/<UUID>/root` trees. Identical Wine ZIPs share
  `WinePackages/<sha256>.zip`. Removed apps and unfinished copies retain their Wine.
- The backup format matches the Mac format through version 8. Restoring creates a
  new app identity and imports the Wine snapshot into shared storage.
- Native host symlinks/junctions and names that cannot be represented on Windows
  are rejected. Guest `.link` files are preserved. Consequently, not every possible
  Mac backup is transferable; cross-machine backup exchange has not been tested.
- Metadata writes are atomic, a second launcher cannot open the same Windows
  library, and an unreadable library is never replaced with an empty one. Recovery
  journals and launcher preferences are Windows-specific.
- File work and downloads run in the background with progress and cancellation.
  A completed copy is inventoried before it becomes visible in the library.
  Interrupted exports retain an ownership marker and are listed in Unfinished Work.
- Windows-version, OpenGL backend and renderer changes run through Wine itself,
  then independently query the result before clearing pending settings or launching
  the app. Resetting the Windows version reads the chosen package's actual default.
  Background configuration uses `-disableLinearMemory` after an intermittent x64
  emulator fault was observed in the Linux shell during repeated Wine commands.
  App launches retain their normal memory settings. A nonzero setup exit or missing
  completion proof always keeps the requested settings pending.
- Processes use argument arrays, redirected/drained output, bounded rotating logs,
  and a Windows job object. Stop sends the native quit command, then kills the
  process tree if necessary after 30 seconds, allowing Wine's server and services
  time to exit normally. Quitting waits for file cleanup.
- Launching apps show a banner with an animated Windows progress bar and a Stop
  button. Cards and details say “Launching…” until the emulator reports its first
  visible window, using the same readiness signal as the Mac UI. Exiting or
  stopping during startup clears the banner too.
- Running apps use their library icon, including custom icons, in the Windows
  title bar, Alt+Tab and taskbar. Each library app has a separate taskbar identity.
  The icon persists through GDI/OpenGL/Vulkan window recreation; apps without a
  readable icon keep the engine's default icon.

See [architecture and sharing assessment](ARCHITECTURE.md) for the core boundary
and a proposed route to sharing actual implementation with macOS.

## Verification

Installed app cards accept files and folders for **Shared Files (Y:)**, including
while the app is running. **Shared Files…** opens the host folder or, when stopped,
runs a copied EXE/MSI in the same app environment. See
[Shared Files](../../../docs/Filesystem.md#shared-files-for-an-installed-app)
for copy, refresh and backup behavior. Rebuild the native engine as well as the UI.

Focused checks:

    dotnet run --project Tests/UI/Boxedwine.UIChecks.csproj -c Release -- C:\Boxedwine2\tmp\theme-checks --themes
    dotnet run --project Tests/Boxedwine.Tests.csproj -c Release -- C:\Boxedwine2\tmp\shared-files-tests --shared-files-only
    dotnet run --project Tests/UI/Boxedwine.UIChecks.csproj -c Release -- C:\Boxedwine2\tmp\shared-files-ui-checks --shared-files

The live Windows probe is tools/testing/wine/tests/shared_files_live.c. Compile it
with i686-w64-mingw32-gcc and run tools/testing/test_shared_files_live.ps1 from the repository
root with -Wine and -Probe. It uses a fresh test prefix and checks host changes,
Wine notifications and guest writes through Y:.

The dependency-free tests exercise metadata, package structure/hash/CRC, paths,
ZIP extraction, import/cancellation, MSI and launch argument boundaries, backups,
Wine trials, removed apps, package retention, recovery, and Wine query parsing.

```powershell
cd project/msvc/BoxedwineUI
dotnet restore BoxedwineUI.sln --configfile NuGet.Config
dotnet run --project Tests/Boxedwine.Tests.csproj -c Release --no-restore -- C:\Boxedwine\tmp\native-ui-tests
dotnet run --project Tests/UI/Boxedwine.UIChecks.csproj -c Release --no-restore -- C:\Boxedwine\tmp\native-ui-previews
dotnet run --project Tests/UI/Boxedwine.UIChecks.csproj -c Release --no-restore -- C:\Boxedwine\tmp\app-settings-checks --app-settings
dotnet run --project Tests/UI/Boxedwine.UIChecks.csproj -c Release --no-restore -- C:\Boxedwine\tmp\storage-checks --storage
dotnet run --project Tests/UI/Boxedwine.UIChecks.csproj -c Release --no-restore -- C:\Boxedwine\tmp\source-import-checks --source-errors
dotnet run --project Tests/UI/Boxedwine.UIChecks.csproj -c Release --no-restore -- C:\Boxedwine\tmp\wine-tool-checks --wine-tools
```

Native runtime icon checks (from the repository root):

```powershell
tools/testing/test_windows_app_identity.ps1
dotnet run --project project/msvc/BoxedwineUI/Tests/UI/Boxedwine.UIChecks.csproj -c Release -- C:\Boxedwine\tmp\native-ui-icon-checks --icon-engine C:\Boxedwine\tmp\windows-app-identity-checks\x64\identity.exe
```

These check transparency and aspect ratio, app identity isolation, malformed-icon
fallback, repeated GDI/OpenGL window creation, and the actual launcher-to-native
process handoff. Use `-Platform ARM64 -CompileOnly` to cross-build the native test.

The UI harness renders the app's own WPF tree and opens/closes its own dialogs;
it checks live theme switching and produces 16 preview images. It does not automate
or capture other desktop applications. Interactive desktop access was requested
during development, but its app-specific approval timed out; manual keyboard,
accessibility, native file picker and full-screen interaction checks remain useful.

Optional integration switches for the core test runner:

```powershell
dotnet run --project Tests/Boxedwine.Tests.csproj -c Release --no-restore -- C:\Boxedwine\tmp\native-ui-tests --wine C:\path\TinyCore15Wine11.0.zip --catalog Assets/Catalog/catalog.xml --network --emulator bin/Release/net10.0-windows/Runtime/BoxedwineEngine.exe
```

`--network` downloads and verifies Bang! Bang! and NetSurf into a disposable library.
`--emulator` checks Wine configuration and defaults and runs a Wine command. Separate
lifecycle tests cancel a fresh launch before its first window and stop a Wine
script after it writes a ready marker. The first desktop frame alone does not
prove an app has finished starting. Both tests require exit code 0; forced
termination is a failure. The offline suite also checks that a child can complete
cleanup lasting longer than five seconds.

`--window-check` additionally checks the first visible desktop frame and cancels
at that point, instead of running the Wine configuration checks. That is still
startup cancellation and requires exit code 0, without the force-stop fallback.
It needs Wine's `wine11_desktop_close_timer.patch`; the published v37 filesystem
still exhibits the desktop-manager startup race and fails this regression.

To run only the shutdown regression and these two lifecycle tests:

```powershell
dotnet run --project Tests/Boxedwine.Tests.csproj -c Release --no-restore -- C:\Boxedwine\tmp\native-ui-tests --runtime-only --wine C:\path\TinyCore15Wine11.0.zip --emulator bin/Release/net10.0-windows/Runtime/BoxedwineEngine.exe
```

The previous Wine 11/filesystem 13 pin was used
for the recorded real-runtime validation. All 34 recipes parse; this is not a gameplay/installer
compatibility test of all 34 demos. x64 was exercised; ARM64 was not.
