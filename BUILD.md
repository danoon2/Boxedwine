# Boxedwine - How to Build

## Download the source

You can use git:

git clone https://github.com/danoon2/Boxedwine.git

or you can download a zip of the source from github

https://github.com/danoon2/Boxedwine/archive/refs/heads/master.zip

Boxedwine uses SDL3 on Windows, macOS, Linux and Emscripten. Windows and
macOS use the [pinned release](resources/sdl3.lock.json). Linux prefers
a system SDL3 and can build the pinned version. The branch's Emscripten
SDK supplies its own SDL3 port. See [Building and testing SDL3](project/shared/sdl3/README.md).

## Windows

Install Visual Studio 2022.  There is a free Community version that works which is what I use to do most of my development

https://visualstudio.microsoft.com/vs/community/

Install the C++ CMake tools component. MSBuild downloads and verifies SDL3 on the first build and caches the static library under `project/msvc/BoxedWine/Build/sdl3` for each platform and runtime configuration.

Once installed, you can open project\msvc\BoxedWine\BoxedWine.sln

There are no dependencies.

For the native Windows frontend, see [Native Windows UI](project/msvc/BoxedwineUI/README.md).
It uses WPF and .NET 10 with Windows light/dark themes. Run
`project\msvc\BoxedwineUI\build.ps1 -BuildRuntime -Test` in PowerShell to build its
separate emulator and UI. The existing Windows solution above remains available.

Jenkins packages the framework-dependent native UI in `Deploy/Win64` and
`Deploy/WinARM64`, and retains the existing frontend in `Deploy/Win32`. All three
folders go into the existing combined build ZIP. The native UI requires an installed
[.NET 10 Desktop Runtime](https://dotnet.microsoft.com/en-us/download/dotnet/10.0)
matching its architecture, and offers a download prompt if it is missing.
Windows packaging downloads a pinned .NET 10 SDK into the workspace on first use;
workers need access to Microsoft's .NET downloads and NuGet.org for publishing. Run
`tools\jenkins\build-windows.ps1 -Platform x64` (or `ARM64` / `Win32`) to reproduce
a target's packaging locally. See the UI README's Jenkins release section for
the folder layout and the separate command-line executable used by automation.

The [26R2 Windows installer](project/msvc/installer/README.md) is a separate
local release step. From the repository root, run
`./project/msvc/installer/build.ps1 -BuildZip C:\releases\build-28.zip` to package
both native Windows targets and the full Wine filesystem. Setup downloads
the matching .NET 10 Desktop Runtime from Microsoft only if needed.
Jenkins keeps its ZIP.

## Mac

The native Mac UI needs Xcode with Swift 6 and a macOS 15 or newer SDK (validated with Xcode 26.5). The current native app targets Apple Silicon and macOS 15 or later.

https://developer.apple.com/xcode/

For the native UI, open `project/mac-xcode/Boxedwine.xcworkspace` in Xcode and
build the `BoxedwineUI` scheme. Its engine target automatically prepares the
pinned SDL and MoltenVK dependencies, downloading them if no verified copy is
available. Alternatively, run `project/mac-xcode/buildNative.sh` from a
terminal; it uses the same Xcode build phase. An uncached first build requires
network access. Other Mac packaging scripts may prepare additional legacy
dependencies themselves.

See the [native macOS build instructions](docs/How-To-Build-Boxedwine.md#macos) for a local build and engine overrides. The `BoxedwineUI` scheme and build script build the native UI and the `Boxedwine` emulator with the old Mac UI disabled, targeting Apple Silicon and macOS 15+. All Mac targets use native OpenGL and omit software Mesa and its dependency libraries; the downloaded dependency archive may still contain these unused build inputs. Debug enables unsandboxed debugging; the `Boxedwine` scheme waits to attach to a launched emulator, and `BoxedwineUI-Sandbox` tests sandbox behavior. Debug, Sandbox, and Release builds run the [native bundle audit](project/mac-xcode/Boxedwine/BoxedwineUI/Tools/audit-native-bundle.py).

The native macOS engine launches through `NSWorkspace` with its own sandbox and file-picker permissions. See [the engine launch protocol](project/mac-xcode/ENGINE-LAUNCH.md) for third-party frontends and launch regression tests.

Jenkins uses [buildRelease.sh](project/mac-xcode/buildRelease.sh) to archive the native UI with its embedded emulator as `bin/Boxedwine.app`, without a Wine filesystem. It then uses [signNative.sh](project/mac-xcode/signNative.sh) with the existing Developer ID identity, audits every embedded binary, and notarizes and staples the app before packaging `Deploy/Mac/Boxedwine.zip`. The Mac stage in [Jenkinsfile](Jenkinsfile) records the signing, notarization, and packaging commands.

The native demo catalog and icons are downloaded at build time using the shared pin in `resources/demo-catalog.lock.json`. An exact verified cache works offline. Local Xcode builds warn and omit demos if the pinned package is unavailable; Jenkins fails instead. No catalog fallback is stored in Git. See [Shared demo catalog](resources/DEMO_CATALOG.md) for cache settings and publishing updates.

The emulator’s Debug configuration uses `CLANG_CXX_STANDARD_LIBRARY_HARDENING=extensive`. Xcode 26.5 otherwise enables debug-mode checks that walk the whole JIT address map on each insertion or removal, making Wine startup appear stuck. Extensive mode retains standard-library safety checks without those internal invariant scans; emulator assertions, debug symbols, and unoptimized source-level debugging remain enabled.

The native target prepares the pinned universal SDL3 framework and public-API MoltenVK before linking. It uses cached downloads when available.

## Linux

You need to have GCC 12 or highter.  This means running Debian 12 or Ubuntu 23 or higher

package you might need to install:

zlib1g-dev
libminizip-dev
pkg-config
libx11-dev
libwayland-dev
libssl-dev
libcurl4-openssl-dev

Install `libsdl3-dev` if available. Otherwise install the development packages listed in [the Ubuntu build image](project/linux/packaging/Dockerfile). The makefile builds a private static SDL3 under `Build/SDL3` using CMake 3.24+. On x86_64 and ARM64 hosts without CMake it uses curl to download a checksum-verified copy there. For offline builds, install CMake and pass `SDL3_ARCHIVE=/absolute/path/to/SDL3.tar.gz` matching the pinned checksum.

In project/linux, run

make

## Emscripten

From the checkout root in Bash on Linux or macOS, run

```bash
source tools/jenkins/emscripten-env.sh
make -C project/emscripten release
```

The same helper runs in Jenkins for web builds, app automation builds and
browser unit tests. Change [emsdk-version](project/emscripten/emsdk-version)
to select a different release on a branch. Use an exact numeric SDK tag.
The first build per account downloads that tag and installs the tools in
`~/boxedwine-emsdk/<version>`. Concurrent jobs share a per-version install lock.
Later builds reuse the installation without switching the active SDK in
`~/emsdk` or the Mac's shared SDK. Each managed installation uses its own
prepopulated compiler cache under `upstream/emscripten/cache`.

Provisioning requires Git, network access and Python 3.10+ for emsdk 7.
On Apple Silicon the helper uses Homebrew Python when available.
Set `BOXEDWINE_EMSDK_HOME` to change the installation parent, or
`BOXEDWINE_EMSDK_ROOT` to use a specific, already activated SDK directory
without provisioning. This last option uses a per-user cache under
`${XDG_CACHE_HOME:-$HOME/.cache}/boxedwine/emscripten/<version>` so the
provided SDK can be read-only. The helper checks `emcc -dumpversion` against
the pin in either case.

### Jenkins unit tests

The ST JIT and MT JIT unit-test binaries are each built once and stashed, then
each run as 16 independent batches on the `emscripten` worker pool. Each free
worker takes another batch from either target, including after finishing the
unbatched ST interpreter suite. No executor is held while the batches wait for
workers. Each batch uses a separate workspace and Firefox profile, has a
15-minute execution timeout, and archives its own console log. The two targets
use separate stashes and log names (`st-jit-<index>.log` and `mt-jit-<index>.log`).
The two Linux workers and Mac M4 should each have the `emscripten` label and keep
one Jenkins executor. Concurrent MT JIT browser runs caused memory pressure and
timeouts during Mac validation.

Unit-test workers use `/usr/bin/firefox` on Linux and
`/Applications/Firefox.app/Contents/MacOS/firefox` on macOS.
Set `BOXEDWINE_FIREFOX` to override the executable.

From the repository root, use `source tools/jenkins/emscripten-unit-test-env.sh`
to load the same environment as Jenkins. The pin and helpers are included in both JIT
stashes so batches can move between Linux and macOS without checking out or
rebuilding the source. Web packaging and AbiWord browser automation use
`emscripten && linux64`; the packaging assets in `/var/www/buildfiles` are only
available on the Linux x64 worker.

The test runner assigns entries to batches by index modulo batch count, so every
test runs exactly once and expensive instruction families are spread across
batches. New tests are included automatically. Full test thoroughness is retained;
the pipeline does not pass `-fast`.

To reproduce the first ST JIT batch after `make testJit`:

```sh
cd project/emscripten/Build/TestJit
emrun --browser=firefox 'boxedwine.html?-shard&0&16'
```

For MT JIT, use `make testMultiThreadedJit` and its build directory:

```sh
cd project/emscripten/Build/TestMultiThreadedJit
emrun --browser=firefox 'boxedwine.html?-shard&0&16'
```

`-shard index count` uses a zero-based index. Add `&-list` to print the selected
test indexes and names without executing them. The Windows and Linux test
executables accept the same arguments. Existing positional `start count threads`
arguments still work and, if combined with `-shard`, select the range to split.

### Mac App Store edition

`project/mac-xcode/buildAppStore.sh [--skip-dependencies] /absolute/path/TinyCore15Wine11.0.zip TEAMID`
archives the native UI with `BOXEDWINE_BUILD_VARIANT=BOXEDWINE_APP_STORE`.
This becomes a Swift compilation condition: Wine 11 and Wine's Minesweeper are
included, and Wine download/version-switching UI is disabled. Local apps require
no download. Users can import collection JSON from a local file or URL, browse
its listings, and choose apps to download and install using the included Wine.
Collections support remote icons and manual refresh. Direct app/installer URL
imports remain unavailable in this edition.
The supplied Wine ZIP must match the exact branch pin in `Resources/WindowsSupport`.
The bundle phase skips fetching the demo catalog and strips any catalog left by
an earlier build. Collection folders appear after import. It includes only
Wine 11's pin and retains the shared privacy manifest's hosting-log disclosures
for optional downloads. Windows programs still have network access.

To test this edition locally with ad-hoc signing, run:

```sh
./project/mac-xcode/buildNative.sh --configuration Release /absolute/path/TinyCore15Wine11.0.zip BOXEDWINE_BUILD_VARIANT=BOXEDWINE_APP_STORE
```

Debug, Sandbox, and ordinary Release builds default to `BOXEDWINE_DIRECT`.
`buildRelease.sh` explicitly selects that variant for Jenkins, keeps the complete
Wine list and demo catalog, and omits the Wine ZIP so users download it as needed.
`audit-native-bundle.py --app-store` verifies the Store edition's bundled package,
catalog absence, privacy declarations, and absence of URLSession imports in the
launcher. The bundle preparation step removes quarantine attributes from the
assembled app before signing; the Store audit rejects any that remain, including
on nested resources and directories. The public privacy policy source is
`project/mac-xcode/privacy.html`;
its updated edition-specific wording must be uploaded when changing distribution.

### Optional App Store tips

The Store edition includes **Boxedwine → Support Boxedwine…**. Tips use StoreKit 2
consumable purchases and never unlock features. The direct/Jenkins edition does
not include the purchase code or support window. Product names and prices come
from Apple; missing products or an unavailable connection leave the app usable.
There is no developer payment server or stored purchase history. The transaction
listener starts with the library and finishes only verified tip transactions,
including interrupted purchases and later Ask to Buy approvals.

Configure these consumables in App Store Connect, with United States as the
base region and Apple's comparable prices elsewhere:

| Product ID | Display name | US price |
| --- | --- | --- |
| `org.boxedwine.app.tip.small` | Small Tip | $2.99 |
| `org.boxedwine.app.tip.medium` | Medium Tip | $4.99 |
| `org.boxedwine.app.tip.large` | Large Tip | $9.99 |

Description: **Optional one-time tip. All features remain free.** Add a screenshot
of the support window for review. The first purchases must be submitted with an
app version; they also require an active Paid Apps agreement and the account's
banking/tax setup. The app remains free in Pricing and Availability.

Run purchase-state tests with:

```sh
swift test --package-path project/mac-xcode/Boxedwine/BoxedwineUI -Xswiftc -DBOXEDWINE_APP_STORE --filter TipStoreTests
```

For local StoreKit testing, build the Store edition and choose
`BoxedwineUI/Tests/Fixtures/BoxedwineTips.storekit` under the Xcode scheme's
**Run → Options → StoreKit Configuration**. Run from Xcode to activate Apple's
local test environment. The fixture is not bundled in distribution builds.
Check a successful tip, a second tip of the same amount, cancellation, declined
payment, Ask to Buy approval, and an interrupted purchase. Switch the scheme's
StoreKit Configuration back to **None** for App Store sandbox/TestFlight testing.
No restore button is needed for consumable tips because there is no entitlement.
