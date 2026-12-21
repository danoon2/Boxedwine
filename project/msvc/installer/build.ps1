# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding(DefaultParameterSetName='Folders')]
param(
    [Parameter(ParameterSetName='Folders')][string]$DeployDirectory,
    [Parameter(ParameterSetName='Zip',Mandatory)][string]$BuildZip,
    [string]$Filesystem,
    [string]$OutputDirectory,
    [string]$MakeNSIS
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$versionHeader = Get-Content -LiteralPath "$root\include\boxedwine.h" -Raw
if ($versionHeader -cnotmatch '(?m)^#define BOXEDWINE_VERSION_STR "([0-9]+R[0-9]+)"') {
    throw 'Missing Boxedwine release in include/boxedwine.h.'
}
$release = $Matches[1]
if (!$DeployDirectory) { $DeployDirectory = "$root\project\msvc\Deploy" }
if (!$OutputDirectory) { $OutputDirectory = "$root\tmp\installer-$release" }
if (-not $MakeNSIS) {
    $compiler = Get-Command makensis.exe -ErrorAction SilentlyContinue
    if ($compiler) { $MakeNSIS = $compiler.Source }
    else { $MakeNSIS = "${env:ProgramFiles(x86)}\NSIS\makensis.exe" }
}
if (-not (Test-Path -LiteralPath $MakeNSIS -PathType Leaf)) { throw 'Install NSIS 3 or pass -MakeNSIS path\to\makensis.exe.' }
$MakeNSIS = (Resolve-Path -LiteralPath $MakeNSIS).Path
$out = (New-Item -ItemType Directory -Force -Path $OutputDirectory).FullName
$cache = (New-Item -ItemType Directory -Force -Path "$out\inputs").FullName
$work = (New-Item -ItemType Directory -Path "$root\tmp\nsis-$([guid]::NewGuid().ToString('N'))" -Force).FullName

function Get-WineFilesystem([string]$Url, [string]$Hash) {
    $path = Join-Path $cache ([IO.Path]::GetFileName($Url))
    if (-not (Test-Path -LiteralPath $path)) {
        Write-Host "Downloading $Url"
        $ProgressPreference = 'SilentlyContinue'
        $partial = "$work\$([IO.Path]::GetFileName($path))"
        Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $partial
        if ((Get-FileHash -LiteralPath $partial).Hash -ne $Hash) { throw "Checksum mismatch for $Url" }
        Move-Item -LiteralPath $partial -Destination $path
    }
    return $path
}

try {
    if ($BuildZip) {
        $DeployDirectory = (New-Item -ItemType Directory -Path "$work\Deploy").FullName
        & tar.exe -xf (Resolve-Path -LiteralPath $BuildZip).Path -C $DeployDirectory Win64 WinARM64
        if ($LASTEXITCODE -ne 0) { throw 'Could not extract Win64 and WinARM64 from the Jenkins ZIP.' }
    }
    $deploy = (Resolve-Path -LiteralPath $DeployDirectory).Path
    $fileVersion = $null
    foreach ($platform in 'x64', 'ARM64') {
        $folder = if ($platform -eq 'x64') { "$deploy\Win64" } else { "$deploy\WinARM64" }
        & "$root\tools\jenkins\check-windows-package.ps1" -Directory $folder -Platform $platform
        $version = (Get-Item -LiteralPath "$folder\Boxedwine.exe").VersionInfo
        if (!$version.ProductVersion.StartsWith("$release (") -or ($fileVersion -and $version.FileVersion -ne $fileVersion)) {
            throw "Use matching $release Windows builds."
        }
        $fileVersion = $version.FileVersion

        # Uninstall only shipped files, even when a custom directory contains other data.
        $items = Get-ChildItem -LiteralPath $folder -Recurse -Force
        $commands = foreach ($item in ($items | Sort-Object FullName -Descending)) {
            $relative = $item.FullName.Substring($folder.Length + 1)
            if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or $relative -match '[\x24"]') {
                throw "Unsupported deployment entry: $relative"
            }
            if ($item.PSIsContainer) { 'RMDir "$INSTDIR\' + $relative + '"' }
            else { 'Delete "$INSTDIR\' + $relative + '"' }
        }
        $commands | Set-Content -LiteralPath "$work\remove-$platform.nsh" -Encoding UTF8
    }
    foreach ($shared in 'Resources\WindowsSupport\packages.json', 'Boxedwine.Library.dll') {
        if ((Get-FileHash -LiteralPath "$deploy\Win64\$shared").Hash -ne (Get-FileHash -LiteralPath "$deploy\WinARM64\$shared").Hash) {
            throw "Deployments disagree on $shared. Use both folders from the same build."
        }
    }
    $catalog = Get-Content -LiteralPath "$deploy\Win64\Resources\WindowsSupport\packages.json" -Raw | ConvertFrom-Json
    $entries = @($catalog.PSObject.Properties)
    if ($entries.Count -ne 1 -or
        $entries[0].Name -cnotmatch '^https://boxedwine\.org/v2/([1-9][0-9]*)/TinyCore\d+Wine[\d.]+\.zip$' -or
        $Matches[1] -cne $entries[0].Value.filesystemVersion) {
        throw 'Expected the full Wine ZIP under its numbered filesystem revision in the Windows support catalog.'
    }
    $pin = $entries[0].Value
    if (!$Filesystem) { $Filesystem = Get-WineFilesystem $entries[0].Name $pin.sha256 }
    $wine = Get-Item -LiteralPath $Filesystem
    if ($wine.Length -ne $pin.bytes -or (Get-FileHash -LiteralPath $wine.FullName).Hash -ne $pin.sha256) {
        throw "Expected full Wine filesystem $($pin.filesystemVersion) matching the deployed packages.json."
    }

    & dotnet build "$PSScriptRoot\InstallWine\InstallWine.csproj" -c Release --nologo -o "$work\helper" `
        --configfile "$PSScriptRoot\..\BoxedwineUI\NuGet.Config" "-p:BaseIntermediateOutputPath=$work\obj/" "-p:PackageDirectory=$deploy\Win64"
    if ($LASTEXITCODE -ne 0) { throw 'Building the Wine import helper failed.' }

    $installer = "$out\Boxedwine$release.exe"
    & $MakeNSIS /V2 /WX "/DDEPLOY=$deploy" "/DWORK=$work" "/DOUTPUT=$installer" "/DFILEVERSION=$fileVersion" "/DRELEASE=$release" `
        "/DWINE=$($wine.FullName)" "$PSScriptRoot\nsis\Boxedwine.nsi"
    if ($LASTEXITCODE -ne 0) { throw 'NSIS compilation failed.' }
    $digest = Get-FileHash -LiteralPath $installer
    "$($digest.Hash.ToLowerInvariant())  $([IO.Path]::GetFileName($installer))" | Set-Content -LiteralPath "$installer.sha256" -Encoding ASCII
    $digest
} finally {
    $scratch = (Resolve-Path -LiteralPath $work).Path
    if ([IO.Path]::GetDirectoryName($scratch) -eq "$root\tmp" -and [IO.Path]::GetFileName($scratch) -match '^nsis-[0-9a-f]{32}$') {
        Remove-Item -LiteralPath $scratch -Recurse -Force
    }
}
