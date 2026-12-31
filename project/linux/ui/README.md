# Native Linux UI

This frontend uses Python 3, GTK 4.14+, and libadwaita 1.5+. It runs the C++
Boxedwine emulator as a child process. All frontend sources and build integration
live in `project/linux`; the Mac icon assets, release pins, and demo catalog
validator remain shared repository resources.

## Supported baseline

Native packages: Debian 13+, Ubuntu 24.04+, Linux Mint 22+, or Fedora 40+ with
GTK 4.14 and libadwaita 1.5. Use a currently maintained Fedora release. The source
supports x86-64 and AArch64; compile the engine on the target architecture.
Python 3.12+ is the tested baseline (the backend uses Python 3.10-compatible syntax).
Debian 12's normal packages do not meet the GTK/libadwaita baseline. The
[Flatpak](#flatpak) uses its own GNOME runtime.

Install the UI dependencies on Debian/Ubuntu/Mint:

```sh
sudo apt install python3-gi gir1.2-gtk-4.0 gir1.2-adw-1
```

On Fedora:

```sh
sudo dnf install python3-gobject gtk4 libadwaita
```

The emulator also needs the existing Linux build dependencies from
`project/linux/buildInstructions.txt` (C++20 compiler, SDL3, Wayland, OpenGL, zlib,
curl, and OpenSSL development packages).

The CD-ROM status bar supports native Wayland and X11. On Wayland, the bar and
disc menu use subsurfaces with their own software buffers, keeping the guest's
drawable and graphics context intact. The bar is hidden in fullscreen; the
disc-menu shortcut remains available. SDL chooses the display backend normally.
Builds require the Wayland client headers/library
(`libwayland-dev` on Debian/Ubuntu, `wayland-devel` on Fedora).
The runtime image picker requires `zenity` or `kdialog`. It runs asynchronously
so the guest keeps drawing and processing input while the picker is open, and
uses Wayland when the guest does, even if the launcher forces its own UI to X11.

Run the status-bar lifecycle and input-routing checks in a desktop session:

```sh
SDL_VIDEO_DRIVER=wayland make -C project/linux test-cdrom-statusbar
SDL_VIDEO_DRIVER=x11 make -C project/linux test-cdrom-statusbar
```

Add `STATUSBAR_TEST_ARGS=--native-picker` to the Wayland command to also open
the installed file picker for five seconds while SDL keeps rendering, then
check that destroying the guest closes the picker. The default test also runs
isolated picker-process tests for selection, cancellation and backend isolation.

The Wayland checks cover software/OpenGL drawing, menu input, guest dimensions,
resize, fullscreen, hide/show, closing and recreation. Also check real mouse
clicks and fractional display scaling in the compositor used for release testing.

## Build and run

From `project/linux`:

```sh
make native-ui JOBS=8
./Build/NativeUI/boxedwine-ui
```

The existing `release` and `test` targets keep their existing behavior.
`native-runtime` builds `Build/Native/boxedwine-engine` with the legacy UI
disabled and the native-launcher stdin protocol enabled. `native-ui` stages a
relocatable frontend, engine in `Runtime/boxedwine-engine`, resources, desktop
entry, and licenses in
`Build/NativeUI`. Staging does not need GTK development headers or network access.
If the exact pinned demo catalog is in the shared build cache, it is bundled.
Otherwise the frontend downloads and verifies it on first use of Demos.

Jenkins packages both architectures in the combined build archive:

```text
Linux/
  x64/
    boxedwine_<version>_amd64.deb
    portable/
      boxedwine-ui
      Runtime/boxedwine-engine
      CommandLine/boxedwine
      ui/                   # Python frontend and shared resources
      org.boxedwine.Boxedwine.desktop
      README.md
  arm64/
    boxedwine_<version>_arm64.deb
    portable/               # Same layout, built on the ARM64 worker
```

`x64` is Linux's `x86_64`; `arm64` is also called `aarch64`. The UI locates
`Runtime/boxedwine-engine` relative to its own launcher, regardless of the working
directory or where the archive is extracted. This is the only default engine
location; old saved engine paths and development-output fallbacks are ignored.
`--emulator` overrides it for one UI process and is never saved.
`CommandLine/boxedwine` is the independent legacy
command-line/automation build; the UI uses its separate native runtime for the
launch/stop protocol. Keep the entire portable folder together. Portable here
means relocatable; the host still needs the runtime dependencies listed above.
Install those dependencies before launching the portable copy. In particular,
having GTK/libadwaita libraries installed does not guarantee that their Python
introspection packages (`gir1.2-gtk-4.0` and `gir1.2-adw-1`) are installed.
The portable `.desktop` file finds `boxedwine-ui` beside itself; keep the shortcut
inside the portable folder. Your file manager may require **Allow Launching** or
**Trust and Launch** the first time. Installing the `.deb` handles dependencies
and adds a regular application-menu entry instead.

## Debian packages

Install the matching `.deb` from its architecture folder:

```sh
sudo apt install ./boxedwine_<version>_amd64.deb
# On ARM64, use boxedwine_<version>_arm64.deb instead.
```

APT installs dependencies. Start Boxedwine from the applications menu or with
`boxedwine-ui`; the independent command-line executable is `boxedwine`. Package
files live under `/usr/lib/boxedwine`, with launchers in `/usr/bin` and the icon
and desktop entry under `/usr/share`. User apps and Wine downloads remain in
`~/.local/share/boxedwine` (or `$XDG_DATA_HOME/boxedwine`). Removing or upgrading
the package does not remove that library. Installing a downloaded package does
not subscribe the machine to an update repository; install newer `.deb` files
with APT as they become available.

Build on a Debian/Ubuntu-family machine of the target architecture, with the
compiler dependencies above plus `python3`, `dpkg-dev`, `binutils` and `xz-utils`:

```sh
make deb
# Optional explicit release version:
make deb DEB_ARGS='--version 27.0.0-1'
```

This stages the UI, private engine, and CLI, then creates a package in
`Build/Packages`. To package already-built/staged binaries:

```sh
python3 ui/build.py --console Build/Release/boxedwine
python3 package_deb.py --architecture amd64 --output Build/Deploy/Linux/x64
# On a Debian-family ARM64 host, use --architecture arm64 and Linux/arm64.
```

The packager checks both ELF architectures and derives shared-library
dependencies using `dpkg-shlibdeps`, in addition to the UI's explicit minimum
versions. It requires no root privileges and does not install anything. Build
against the oldest supported library baseline (Ubuntu 24.04 for Ubuntu/Mint),
then test on the supported distributions. Building on a newer system can raise
the generated minimum library versions; renaming a package does not change its
compatibility. Missing shared-library package information fails the build.

The default version is `BOXEDWINE_VERSION_DISPLAY` from `include/boxedwine.h`
plus `-1`. Jenkins uses `-0~ci<BUILD_NUMBER>`, which sorts before the corresponding
`-1` release. Jenkins saves each `.deb` beside `portable/` and exposes the `.deb`
files as individual artifacts as well as including them in the combined ZIP.
The x64 worker builds directly on its Debian-family host. The M1 ARM64 worker
runs Fedora Asahi and uses the Ubuntu 24.04 container described below.

### Container builds on Fedora Asahi

Install Podman on the M1 once:

```sh
sudo dnf install podman
```

As the account running the Jenkins agent, verify `podman info` succeeds without
sudo. Rootless Podman needs subordinate UID/GID mappings for that account in
`/etc/subuid` and `/etc/subgid`; configure them using the host's account-management
tools if they are missing. Docker is also supported if the Jenkins account can
use it. The build prefers Podman when both are available; `--engine docker` or
`BOXEDWINE_CONTAINER_ENGINE=docker` selects Docker explicitly.

From `project/linux` on the M1:

```sh
python3 build_deb_container.py --architecture arm64
```

This builds the image in `packaging/Dockerfile`, compiles both executables
against Ubuntu 24.04 libraries, runs the backend/packaging tests, and exports
the `.deb` beside `portable/` in `Build/Deploy/Linux/arm64`. Jenkins passes
`--revision "0~ci${BUILD_NUMBER}" --jobs 8`. The image layers are cached by the
container engine; first use requires network access to download Ubuntu and its
build dependencies. GTK/Python UI runtime packages are installed by APT on the
end user's system, not needed for the headless container build.

Compilation is native ARM64, without CPU emulation. Packaging Fedora-built
binaries inside an Ubuntu container would still risk incompatible libraries,
so the container always builds from source. Host object files, build outputs,
custom `linux_build` libraries and Git metadata are excluded from its input.
Only a temporary output directory is mounted, with SELinux labelling for
Fedora. Output files belong to the invoking account, and previous published
artifacts are replaced only after a successful complete build. The host's
compiler and system packages are not modified.

The same helper supports `--architecture amd64` on an x64 host. It requires a
matching CPU; it does not cross-compile. Runtime validation on target machines
is still required, especially for the M1's 16 KiB page-size environment.

## Flatpak

### Install and run

Use the x64 bundle on x86_64 and the arm64 bundle on aarch64. From the directory
containing the downloaded file, run the following commands. Substitute
`Boxedwine-linux-arm64.flatpak` on Arm64.

```sh
flatpak install --user ./Boxedwine-linux-x64.flatpak
flatpak run org.boxedwine.Boxedwine
```

Flatpak can fetch the GNOME runtime from Flathub. Boxedwine offers to
download Windows support the first time you need it. The Flatpak keeps its
library in `~/.var/app/org.boxedwine.Boxedwine/data/boxedwine`, separate from
the native Linux library. Use the file chooser to grant access to files.
For installers with several files, select the folder that contains them.

### Build a local bundle

On each target architecture, start in `project/linux` with Python 3 and
Flatpak installed. The following commands configure Flathub and install
the build tools for your user account.

```sh
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install --user flathub org.gnome.Platform//50 org.gnome.Sdk//50
python3 build_flatpak.py --jobs 6
```

The script verifies the Zenity source archive and compiles the disc picker
and Boxedwine inside the GNOME SDK. It writes a standalone bundle to
`Build/Deploy/Linux/x64/` or `Build/Deploy/Linux/arm64/`. It does not install
the app or publish it to a repository. These local bundles are unsigned.

After installing the bundle, run this test in a graphical session with the
pinned full Wine filesystem. Add `--catalog /path/to/catalog.zip` to include
the Demos screen. The test uses temporary libraries inside the sandbox.

```sh
python3 ui/tests/flatpak_smoke.py --wine /path/to/TinyCore15Wine11.0.zip
```

## Manual staging and installation

To include the standalone build when staging locally:

```sh
make release
make native-runtime JOBS=8
python3 ui/build.py --console Build/Release/boxedwine
```

Run directly from the source tree after `make native-runtime`:

```sh
./boxedwine-ui --emulator Build/Native/boxedwine-engine
./boxedwine-ui --library /tmp/boxedwine-test-library --emulator /path/to/boxedwine-engine
```

Optional installation (no installation happens during the normal build):

```sh
python3 ui/build.py --prefix "$HOME/.local"
# Distribution packaging example:
python3 ui/build.py --prefix /usr --destdir /tmp/boxedwine-package
```

Put the prefix's `bin` directory on PATH for desktop launchers. A package should
declare its GTK, libadwaita, Python GObject, OpenGL, curl, OpenSSL and zlib
runtime dependencies. For Debian-family systems, prefer the `.deb` package.
RPM and a signed APT update repository are not provided yet.

## Behavior and data

The default library is `$XDG_DATA_HOME/boxedwine`, or
`~/.local/share/boxedwine`. `--library` selects a separate library. The engine
defaults to the bundled `Runtime/boxedwine-engine`; `--emulator PATH` provides a
temporary debugging override. Missing or non-executable engines produce an error
with the selected path, without searching for another build. Launch logs record
the engine path. A file lock prevents concurrent
Linux frontends from editing the same library. Reopening a library activates its
existing window; `--open APP_ID` also opens that saved app through the running
launcher.

The launcher registers its bundled icon even when run without installation.
Launched apps use their library icon (custom, demo, built-in, or extracted EXE)
on X11. Matching hidden desktop entries supply the identity/icon on Wayland;
they are stored in `$XDG_DATA_HOME/applications` and point to icons under the
library's `LinuxDesktop` directory. Apps without an icon use the Boxedwine icon.
Entries refresh on launch and do not replace manually installed desktop entries.

Preparation verifies Wine and applies any pending compatibility settings. Wine
checksum results are cached while the package remains unchanged. A progress
dialog appears only after 300 ms, waits for libadwaita's initial presentation
frames before closing, and finishes closing before the launch callback runs.

- Library, recent apps, search, demo catalog, built-in Notepad and Minesweeper.
  Single-click a card for details; double-click an app to open it or a demo to
  install it. Installed demos open their existing copy; removed demos reveal
  their entry in Removed Apps. Right-click a card for its actions, or press
  Shift+F10 / the Menu key while the card has keyboard focus. Running apps offer
  Stop, and removed apps offer Restore or permanent deletion.
- While a game captures the mouse, Ctrl+Alt+G releases it. Click inside the game
  or press Ctrl+Alt+G again to recapture it. The game window title shows the hint;
  switching away also releases the mouse.
- Need for Speed: Hot Pursuit 2 demo defaults to one CPU, including existing
  demo installations, while preserving explicit CPU settings. Its movie loader
  publishes a packet's byte count before its pointer, so another guest thread
  can read the initial `0xbeefbeef` pointer and crash. The intro remains enabled;
  Linux now applies CPU affinity to the correct native thread. Installers,
  alternate executables, and Wine tools do not receive this default.
- Installer file, installer folder, portable folder, and file-drop import.
- Drop one or more ISO or CUE images onto empty library space, or select them
  under **Add to Library → App or installer → Choose file**. Put the installation
  disc first. **Install** runs its autorun program and falls back to Wine Explorer.
  **Browse disc** opens Explorer directly. Use Ctrl+Shift+F12 to switch discs.
  Images stay in place. Keep CUE tracks beside the sheet or in a subfolder.
  Backups save the paths, so keep the original media available.
- In **App Settings → Advanced → Windows support**, [update or roll back
  the filesystem](../../../docs/Filesystem.md#update-an-installed-apps-filesystem) for one app.
- Choose an installed program after setup; run another program in the same
  Windows environment, including an external EXE/MSI after folder-access consent.
  Run Another Program includes Wine Configuration, Registry Editor, Command
  Prompt, Wine Explorer, Add/Remove Programs, Wine Internet Explorer (blank page),
  and Notepad. These tools use the selected app’s root and pinned Wine package;
  they never replace its saved executable or inherit its program arguments.
- App Settings uses the same ordering and wording as the Windows launcher.
  General contains name, program, window size and full screen, mouse sensitivity,
  Windows version, and CD-ROM images. Advanced starts with the saved Wine version,
  then the icon preview, Wine renderer, Wine OpenGL interface, Boxedwine arguments,
  and app arguments. Linux uses the host OpenGL driver; there is no Windows
  implementation selector (Mesa/LLVMpipe/Zink/D3D12).
- Add multiple ISO/CUE images in General. Drag to reorder, use the arrow buttons
  or Alt+Up/Down, and remove images without deleting their files. The first disc
  is inserted at launch; Ctrl+Shift+F12 cycles discs, and the runtime status bar
  can choose a new image. Missing images remain editable and produce an actionable
  launch error. Backups preserve the ordered host paths; choose local replacements
  when moving an app to another machine. All discs use one free drive from E: to Z:.
- Mouse sensitivity controls captured mouse movement, with 100% as normal and a
  Reset button. Existing and pasted `-rel_mouse_sensitivity` values move into the
  General slider. Typed values transfer when leaving the field or saving; invalid
  input remains editable. Legacy 0 means 100%; values from 1 to 1000 are preserved.
  The option is hidden from Advanced and stored once in the shared argument metadata.
- The settings sheet chooses its height when opened, within the parent window.
  Adding discs then scrolls without resizing it. Save and Cancel stay visible,
  and scrollbars appear only when the content needs them.
- Verified Wine downloads, offline import of the pinned release, and shared
  content-addressed package storage. App packages are pinned independently.
- Mac/Windows version-13 library metadata and version-8 `.boxedwinebackup`
  folders with manifests, file hashes, and embedded Wine. Restoring a backup
  creates a new app identity. Use backups to transfer apps across hosts; do not
  share a live library with a different platform's frontend.
- Removed Apps, restore, permanent deletion, optional immediate deletion,
  journaled file-copy recovery, inline storage size, and unused-package cleanup.
- Troubleshooting, installer rerun, bounded/rotated logs and export, help,
  keyboard shortcuts, and license information.

After an auxiliary program exits, the launcher reads the environment’s global
Windows version, DirectDraw/Direct3D renderer values, and Wine GLX/EGL setting
back into App Settings. Readback never applies settings. Unrepresentable registry
values appear as “Custom (set in Wine)” and are preserved until the user explicitly
chooses a supported setting. Explicit UI changes still waiting to be applied are
kept. Failed/interrupted readback is retried before launching or opening App
Settings again; the retry marker persists if the launcher closes with a tool open.
The readback log is `Logs/configuration.log` inside the app directory.

Windows version and Wine graphics changes remain pending until guest commands
confirm the requested result. A failed preparation never silently launches with
unconfirmed settings. App launches preserve argument boundaries, never use a
host shell, and stop through the engine's `quit` protocol, with process-group
termination as a fallback. Output is drained even when the 4 MB log limit is
reached. Host symlinks and archive traversal are rejected during imports and
backups; Boxedwine guest `.link` files remain ordinary data files.

The engine and Wine are compatibility tools, not a security sandbox for hostile
Windows software. External programs receive writable access to the selected
host directory. Downloads are restricted to checksum-pinned boxedwine.org URLs.

## Validation

Installed app cards accept files and folders for **Shared Files (Y:)**, including
while running. **Shared Files…** opens the host folder or runs a copied EXE/MSI
when the app is stopped. See
[Shared Files](../../../docs/Filesystem.md#shared-files-for-an-installed-app).
The feature requires an engine rebuilt with the UI.

Focused checks:

    python3 ui/tests/test_shared_files.py
    GDK_BACKEND=x11 xvfb-run -a python3 ui/tests/shared_files_ui_smoke.py

For a real Wine check, compile tools/testing/wine/tests/shared_files_live.c with
i686-w64-mingw32-gcc. From the repository root, run
tools/testing/wine/run_shared_files_live.py with --engine, --wine and --probe.
Use xvfb-run when testing without a display.

```sh
make test-ui
python3 ui/tests/gui_smoke.py --output /tmp/boxedwine-ui-smoke
python3 ui/tests/app_settings_ui_smoke.py  # General/Advanced, CD-ROMs, mouse transfer, both themes
python3 ui/tests/launch_ui_smoke.py  # Progress lifecycle, icons, and desktop activation
python3 ui/tests/launch_card_smoke.py  # Launch/Stop controls and fixed icon positions, light/dark, X11/Wayland
python3 ui/tests/scroll_smoke.py  # Refresh/search/navigation and selected-card visibility
python3 ui/tests/source_import_ui_smoke.py  # Inline URL errors, cancellation, and retry
python3 ui/tests/disc_install_ui_smoke.py  # ISO/CUE drops, picker, review, Install and Browse disc
python3 ui/tests/pointer_smoke.py  # X11 + libXtst; uses actual pointer clicks
python3 ui/tests/context_menu_smoke.py  # Right-click/keyboard menus, guards, and storage
python3 ui/tests/runtime_smoke.py --wine /path/to/TinyCore15Wine11.0.zip
python3 ui/tests/wine_tools_smoke.py --wine /path/to/TinyCore15Wine11.0.zip
python3 ui/tests/wine_tools_ui_smoke.py
```

The backend tests use temporary libraries and synthetic guest filesystems, with
no network or display required. The GUI smoke test uses the installed native
GTK stack and a display, creates its own temporary library, visits key screens,
and captures screenshots on X11 when ImageMagick is available. For a real launch,
use a separate test library, set up the pinned Wine package, and run Notepad or
Minesweeper. Test Wayland and AArch64 on those environments before distributing
architecture-specific binaries. Packaging tests also check the relocated archive layout,
engine lookup, executable permissions, and staged prefix installation.

The scroll and launch-card checks require an active display and wait for fresh
frames before measuring layout. A Wayland session can remain unlocked and keep
windows mapped with no connected monitor, while never rendering another frame.
Connect the monitor (including switching a shared monitor to that machine), or
use an isolated compositor with a virtual output. These tests report missing
outputs or stalled frames explicitly instead of accepting stale widget bounds.

The Linux-only native control helper uses descriptor reads for stdin: glibc's
blocking `fgets` otherwise holds a stream lock that can prevent a naturally
exiting engine from finishing. The small integration hooks in
`source/sdl/main.cpp` select this helper and a successful native-runtime exit
status; legacy Linux launches and other platforms retain their existing paths.

Validated on Linux Mint 22.1 x86-64 / X11 with GTK 4.14.5, libadwaita 1.5.0,
and Python 3.12: 30 backend/packaging tests; 16 native screen/interaction checks; real Wine
11.0 V13 configuration, default reset, Notepad and Minesweeper startup/stop;
AbiWord download/import and launch/stop through the staged UI; launcher and guest
X11 window icons, per-app window identity, progress-dialog timing/cancellation/
error handling, and desktop activation of an existing launcher; Win16 portable
and installer-recipe imports; PE/NE icon extraction; and a staged `/usr`
installation with a validated desktop entry. Fedora, Debian, Wayland, and
AArch64 have not been exercised on this host.
