# Boxedwine Windows installer

Build this installer locally on Windows with the .NET 10 SDK and NSIS 3
(tested with 3.13). The build reads the Jenkins ZIP or the two Windows
deployment folders. Jenkins continues to produce its usual ZIP independently.

From the repository root, use either command.

```powershell
./project/msvc/installer/build.ps1 -BuildZip C:\releases\build-28.zip
./project/msvc/installer/build.ps1 -DeployDirectory C:\releases\extracted
```

With no arguments the script reads `project\msvc\Deploy`. Use the [Windows
packaging commands](../BoxedwineUI/README.md#jenkins-release-packages) for
local builds. Supply both `Win64` and `WinARM64` from the same build
for the release in `include/boxedwine.h`.
The legacy Win32 frontend remains available in the ZIP.

For 27R1 the output is `tmp\installer-27R1\Boxedwine27R1.exe`. The script prints its
SHA-256 and writes a matching `.sha256` file. It does not sign, publish or
upload the installer.

* `-MakeNSIS` selects a specific `makensis.exe`. The default search checks
  PATH and the standard NSIS installation under Program Files (x86).
* `-OutputDirectory` changes the output location. The `inputs` subdirectory
  caches the full Wine ZIP for offline rebuilds.
* `-Filesystem C:\releases\TinyCore15Wine11.0.zip` uses a local Wine ZIP.
  Its size and SHA-256 must match both deployments' `Resources\WindowsSupport\packages.json`.
  The catalog URL must use the numbered directory matching `filesystemVersion`.
  Without that option the script fetches the full package from the catalog.
* To refresh .NET, update the patch and both EXE SHA-512 values together in
  [nsis/download-runtime.ps1](nsis/download-runtime.ps1) using [Microsoft's 10.0 release metadata](https://builds.dotnet.microsoft.com/dotnet/release-metadata/10.0/releases.json).
  Use the `windowsdesktop` entries for `win-x64` and `win-arm64`.

## What setup installs

Setup selects the native Windows architecture and checks that its .NET host
can load the .NET 10 Desktop Runtime. With a compatible runtime installed,
setup works offline. Otherwise, Windows PowerShell downloads only the matching
x64 or Arm64 installer from Microsoft over HTTPS. Setup checks the pinned
SHA-512 before requesting administrator permission to run that installer.
If the download fails, retry or install the matching [Desktop Runtime](https://dotnet.microsoft.com/download/dotnet/10.0)
manually and rerun setup. Setup checks the runtime again before importing
Wine. A successful install that needs a restart returns 3010.

Boxedwine defaults to `%LOCALAPPDATA%\Programs\Boxedwine`. Setup registers
the app and Start menu shortcut for the current user. A desktop shortcut is
optional. The helper uses the deployed `Boxedwine.Library.dll` to import Wine
into `%LOCALAPPDATA%\Boxedwine\WinePackages\<sha256>.zip` and create
`WindowsSupport\imported-wine.json` when no default exists. It honors
`BOXEDWINE_LIBRARY_DIRECTORY` for custom libraries. Close Boxedwine before setup.

The full Wine filesystem is bundled. Demos and optional graphics drivers
such as Mesa can require downloads when used. Uninstall keeps the library, apps,
saves, Wine packages and shared .NET runtime.

## Verification

In a Windows test account with the matching Desktop Runtime installed, run
the following command on each target architecture.

```powershell
./project/msvc/installer/test.ps1 -Installer ./tmp/installer-27R1/Boxedwine27R1.exe
```

The smoke test uses a temporary program directory and library. It checks the
actual per-user registration and Start menu shortcut, rejects an open library,
reinstalls over an existing default and runs the uninstaller. It stops if an
existing registration or shortcut is present. On a clean machine also test
the administrator prompt and confirm the matching Desktop Runtime is installed.
