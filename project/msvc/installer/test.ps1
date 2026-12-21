# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
# Exercise the release EXE in a Windows test account with the Desktop Runtime installed.
param([Parameter(Mandatory)][string]$Installer)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$installerPath = (Resolve-Path -LiteralPath $Installer).Path
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Boxedwine'
$menu = Join-Path ([Environment]::GetFolderPath('Programs')) 'Boxedwine.lnk'
if ((Test-Path -LiteralPath $key) -or (Test-Path -LiteralPath $menu)) {
    throw 'Use a test account without an existing Boxedwine registration or Start menu shortcut.'
}
$platform = if ([Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'Arm64') { 'ARM64' } else { 'x64' }
$work = (New-Item -ItemType Directory -Force -Path "$root\tmp\installer test $([guid]::NewGuid().ToString('N'))").FullName
$app = "$work\Boxedwine"
$library = "$work\test library"
$original = $env:BOXEDWINE_LIBRARY_DIRECTORY
$env:BOXEDWINE_LIBRARY_DIRECTORY = $library
function Invoke-BoxedwineSetup {
    $p = Start-Process -FilePath $installerPath -ArgumentList "/S /D=$app" -PassThru -Wait -WindowStyle Hidden
    return $p.ExitCode
}
try {
    if ((Invoke-BoxedwineSetup) -ne 0) { throw 'Initial setup failed.' }
    & "$root\tools\jenkins\check-windows-package.ps1" -Directory $app -Platform $platform
    if ((Get-ItemProperty -LiteralPath $key).InstallLocation -ne $app -or
        !(Test-Path -LiteralPath $menu) -or (New-Object -ComObject WScript.Shell).CreateShortcut($menu).TargetPath -ne "$app\Boxedwine.exe") {
        throw 'Incorrect installer registration or shortcut.'
    }
    $catalog = Get-Content -LiteralPath "$app\Resources\WindowsSupport\packages.json" -Raw | ConvertFrom-Json
    $pin = @($catalog.PSObject.Properties)[0].Value
    $default = "$library\WindowsSupport\imported-wine.json"
    $reference = Get-Content -LiteralPath $default -Raw | ConvertFrom-Json
    $package = "$library\WinePackages\$($pin.sha256).zip"
    if ($reference.sha256 -ne $pin.sha256 -or $reference.filesystemVersion -ne $pin.filesystemVersion -or
        (Get-FileHash -LiteralPath $package).Hash -ne $pin.sha256) { throw 'Missing or incorrect Wine filesystem.' }
    $stamp = (Get-Item -LiteralPath $package).LastWriteTimeUtc
    $lock = [IO.File]::Open("$library\.windows-library.lock", 'Open', 'ReadWrite', 'None')
    try {
        if ((Invoke-BoxedwineSetup) -eq 0) { throw 'Setup ignored a locked library.' }
    } finally { $lock.Dispose() }

    # Preserve a different library default, the existing package and unrelated user files.
    $reference.sha256 = 'b' * 64
    $reference | ConvertTo-Json | Set-Content -LiteralPath $default -Encoding ASCII
    $preserved = (Get-FileHash -LiteralPath $default).Hash
    Set-Content -LiteralPath "$app\Resources\keep.txt" -Value 'keep'
    if ((Invoke-BoxedwineSetup) -ne 0 -or (Get-Item -LiteralPath $package).LastWriteTimeUtc -ne $stamp -or
        (Get-FileHash -LiteralPath $default).Hash -ne $preserved) { throw 'Reinstall failed to preserve existing Wine.' }
} finally {
    $env:BOXEDWINE_LIBRARY_DIRECTORY = $original
    if (Test-Path -LiteralPath "$app\Uninstall.exe") {
        $uninstall = Start-Process -FilePath "$app\Uninstall.exe" -ArgumentList /S -WindowStyle Hidden -PassThru -Wait
        if ($uninstall.ExitCode -ne 0) { throw 'Uninstall failed.' }
    }
}
if ((Test-Path -LiteralPath $key) -or (Test-Path -LiteralPath $menu) -or
    (Get-ChildItem -LiteralPath $app -Recurse -File).Count -ne 1 -or !(Test-Path -LiteralPath "$app\Resources\keep.txt") -or
    (Get-FileHash -LiteralPath $default).Hash -ne $preserved -or (Get-FileHash -LiteralPath $package).Hash -ne $pin.sha256) {
    throw 'Uninstall did not remove only the installed application.'
}
Write-Output "Passed $platform installation, library lock, reinstall and uninstall checks in $work"
