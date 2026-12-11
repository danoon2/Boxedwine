# How to build Boxedwine

Boxedwine has native desktop launchers, a standalone engine with the older
frontend, and browser builds. Choose the section for your platform below. The
native launchers use a separate engine configured for their launch and shutdown
protocol; an ordinary standalone engine cannot be substituted by renaming it.

## Get the source

```bash
git clone https://github.com/danoon2/Boxedwine.git
cd Boxedwine
```

Alternatively, choose **Code → Download ZIP** on the
[GitHub repository](https://github.com/danoon2/Boxedwine), extract it, and open
a terminal in the extracted directory. Commands below start at the repository
root unless they say otherwise.

Boxedwine also needs a Wine filesystem ZIP. The native desktop launchers can
download one when needed; building the engine does not include Wine. Browser
builds need a separate filesystem supplied as described below.

### Filesystem downloads

- [Latest complete Wine 11 filesystem](https://boxedwine.org/v2/latest/TinyCore15Wine11.0.zip)
  for desktop or browser use.
- [Latest compact Wine 11 web filesystem](https://boxedwine.org/v2/latest/TinyCore15Wine11.0-web.zip)
  for browser use. The smaller package may omit components needed by some apps;
  try the complete filesystem if an app needs additional Wine files.
- [Current 26R2 base filesystem](https://boxedwine.org/v2/26R2/TinyCore15WineBase.zip)
  for building a Wine filesystem. It does not include Wine or a Wine prefix and
  cannot be used by itself to run Windows apps. Its current contents match the
  [v37 base](https://boxedwine.org/v2/37/TinyCore15WineBase.zip) pinned by the
  Wine build.

The `latest` links move when a filesystem is published. For a reproducible
build, use a numbered URL, such as
[`/v2/59/TinyCore15Wine11.0.zip`](https://boxedwine.org/v2/59/TinyCore15Wine11.0.zip),
and keep the engine and filesystem revisions compatible. The current release's
[legacy catalog](https://boxedwine.org/v2/26R2/filesV2.xml) lists the filesystem
URL and version used by the legacy launcher; native launchers have their own
catalog pins, which may differ from `latest`. The base used by the Wine build
is pinned by version in [wine_builds.json](../tools/buildWine/wine_builds.json).

## Windows

Install Visual Studio 2026 with the **Desktop development with C++** workload.
The native Windows launcher also requires the .NET 10 SDK; a
framework-dependent build requires the .NET 10 Desktop Runtime to run.

### Native Windows application

In PowerShell, from the repository root:

```powershell
./project/msvc/BoxedwineUI/build.ps1 -BuildRuntime -Test
./project/msvc/BoxedwineUI/bin/Release/net10.0-windows/Boxedwine.exe
```

This builds the launcher and its separate native engine and runs the UI tests.
The default platform is x64; use `-Platform ARM64` on the build command for
an ARM64 engine. The build prepares the pinned demo catalog, downloading it if
necessary. See the [Windows UI instructions](../project/msvc/BoxedwineUI/README.md)
for catalog options, publishing, and engine overrides.

### Standalone engine and legacy frontend

Open `project\msvc\BoxedWine\BoxedWine.sln` in Visual Studio. Select the
`Release` configuration and the desired `x64`, `ARM64`, or `Win32` platform,
then choose **Build → Build Solution**. For example, the x64 Release executable
is `project\msvc\BoxedWine\x64\Release\BoxedWine.exe`.

## Linux

### Engine dependencies

The engine requires a C++20 compiler, SDL2, Wayland, OpenGL, zlib, curl, and
OpenSSL development libraries. On Debian/Ubuntu-family systems:

```bash
sudo apt install build-essential libcurl4-openssl-dev libgl-dev libsdl2-dev libssl-dev libwayland-dev zlib1g-dev
```

### Native Linux application

The native launcher additionally needs Python, GTK, and libadwaita. Its tested
baseline is GTK 4.14+, libadwaita 1.5+, and Python 3.12+; see the
[Linux UI instructions](../project/linux/ui/README.md) for supported
distributions, Fedora dependencies, and runtime requirements. On a supported
Debian/Ubuntu-family system, install the UI dependencies:

```bash
sudo apt install python3-gi gir1.2-gtk-4.0 gir1.2-adw-1
```

Then build and run from the repository root:

```bash
cd project/linux
make native-ui JOBS=8
./Build/NativeUI/boxedwine-ui
```

`native-ui` builds the dedicated engine and stages the launcher and its
resources together in `Build/NativeUI`. Keep that directory together when
moving it. Wine and, if needed, the demo catalog are downloaded separately.

### Standalone engine and legacy frontend

```bash
cd project/linux
make release
./Build/Release/boxedwine
```

The Makefile selects CPU options for supported host architectures. Use
`make release JOBS=8` to set the build concurrency explicitly.

## macOS

Install Xcode. The native macOS launcher targets Apple Silicon and macOS 15 or
later; it needs Swift 6 and a macOS 15 or newer SDK. It has been validated with
Xcode 26.5. The engine has separate build configurations from the native UI.

Open `project/mac-xcode/Boxedwine.xcworkspace` in Xcode, select the
`BoxedwineUI` scheme, and build it. The engine target prepares the pinned SDL
and MoltenVK dependencies automatically, using verified cached copies or
downloading them when needed. An uncached first build needs network access.

To build and audit a local Release version from the command line:

```bash
cd project/mac-xcode
./buildNative.sh --configuration Release
open bin/native-build/Build/Products/Release/Boxedwine.app
```

`buildNative.sh` uses the same automatic dependency preparation as Xcode. It
builds and audits a local app; it does not upload or sign it for distribution.
The native UI uses its bundled engine at
`Boxedwine.app/Contents/Helpers/BoxedwineEngine.app/Contents/MacOS/Boxedwine`.
For a one-process debugging override, launch:

```bash
open -n /path/to/Boxedwine.app --args --emulator /path/to/BoxedwineEngine.app/Contents/MacOS/Boxedwine
```

An invalid override produces an error rather than falling back to another
engine. See [BUILD.md](../BUILD.md) for more on the Mac build and packaging.

## Browser (Emscripten)

Install and activate the [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html).
The example assumes it is installed at `~/emsdk`:

```bash
source ~/emsdk/emsdk_env.sh
cd project/emscripten
make jit
```

Choose a target for the build you want:

| Target | CPU and threading | Output directory |
| --- | --- | --- |
| `release` | Single-threaded interpreter; also the default for `make` | `Build/Release` |
| `jit` | Single-threaded WASM JIT | `Build/Jit` |
| `multiThreaded` | Multithreaded interpreter | `Build/MultiThreaded` |
| `multiThreadedJit` | Multithreaded WASM JIT | `Build/MultiThreadedJit` |

Each output contains `boxedwine.html` and the generated runtime files. The
current browser targets use standardized Wasm exception handling; browser
requirements and a legacy exception-encoding option are documented in the
[Emscripten build instructions](../project/emscripten/buildInstructions.md).
The Jenkins browser unit-test environment pins Emscripten 5.0.7; that pin is
for reproducing those tests, not a claim that other SDK versions cannot build.

### Run a browser build locally

The local server below requires Node.js. The build does not download a Wine
filesystem. Download a compatible Wine ZIP into the selected output directory
as `boxedwine.zip`. The Emscripten instructions describe known engine and
filesystem version dependencies. For example, from `project/emscripten` after
`make jit`:

```bash
curl -fL https://boxedwine.org/v2/latest/TinyCore15Wine11.0.zip -o Build/Jit/boxedwine.zip
node server.mjs --root Build/Jit --port 8000
```

Open [http://127.0.0.1:8000/boxedwine.html?p=notepad](http://127.0.0.1:8000/boxedwine.html?p=notepad)
to launch Wine Notepad. The filesystem must include Notepad and the Wine files
it needs. The shell defaults to `boxedwine.zip`; a different ZIP in the served
directory can be selected with `?root=filename.zip&p=notepad`.

To try an existing ready-to-run application, put its ZIP in the same served
directory and use, for example, `?app=game.zip&p=game.exe`. The `p` value must
match the program's path within the mounted app files. Installers and games
with extra files or dependencies may need additional setup.

The included Node server supplies the cross-origin isolation headers required
by multithreaded builds. Those headers also allow the AudioWorklet backend in
single-threaded builds when supported by the browser. If hosting elsewhere,
serve over HTTPS or localhost and configure COOP and COEP as described in the
[Emscripten instructions](../project/emscripten/buildInstructions.md).
They also cover tests, deployment details, and browser-specific limitations.

## Standalone command-line example

The standalone engine can launch a Wine program with an explicit filesystem
and a separate writable root. Replace the ZIP path with the filesystem you
downloaded. For example, from the repository root on Linux:

```bash
mkdir -p /tmp/boxedwine-notepad-root
./project/linux/Build/Release/boxedwine -root /tmp/boxedwine-notepad-root -zip "$HOME/.local/share/Boxedwine/FileSystems2/TinyCore15Wine11.0.zip" /bin/wine notepad
```

On Windows, use the standalone executable and a writable directory in
PowerShell, replacing the ZIP path if your filesystem is elsewhere:

```powershell
New-Item -ItemType Directory -Force "$env:TEMP\boxedwine-notepad-root" | Out-Null
& ./project/msvc/BoxedWine/x64/Release/BoxedWine.exe -root "$env:TEMP\boxedwine-notepad-root" -zip "$env:APPDATA\Boxedwine\FileSystems2\TinyCore15Wine11.0.zip" /bin/wine notepad
```

These example filesystem locations are used by the legacy frontend; the ZIP
can be stored elsewhere. For build configuration flags, see
[buildFlags.txt](../buildFlags.txt).
