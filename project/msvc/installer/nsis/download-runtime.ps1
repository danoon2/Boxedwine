# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
# Run under Windows PowerShell only when the native Desktop Runtime probe fails.
param([Parameter(Mandatory)][ValidateSet('x64', 'arm64')][string]$Architecture)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

# Microsoft's SHA-512 pins from https://builds.dotnet.microsoft.com/dotnet/release-metadata/10.0/releases.json
$patch = '10.0.16'
$hashes = @{
    x64 = '1e4789b5cae57483bf4f2f1e8fe7580e0fec466fb440eefd39230765b2eed77f32bcbe661ca3bc68450446ffb082798c3e628a0388f53096a738a464bf13d58d'
    arm64 = '03590cf4da67af3534a9a9efe9f6461f9609574e3bcce7c1ffa889287f7e46d2609f79209750c5df1754292a82086576905fea2f7926c48ab6b8b258af2fa093'
}
$url = "https://builds.dotnet.microsoft.com/dotnet/WindowsDesktop/$patch/windowsdesktop-runtime-$patch-win-$Architecture.exe"
$destination = Join-Path $PSScriptRoot 'DesktopRuntime.exe'
$partial = "$destination.partial"
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    Invoke-WebRequest -Uri $url -UseBasicParsing -TimeoutSec 300 -OutFile $partial
    # Get-FileHash may be unavailable in the 32-bit Windows PowerShell host
    # started by NSIS. Stream the file through the system SHA-512 provider.
    $sha512 = [Security.Cryptography.SHA512]::Create()
    $stream = [IO.File]::OpenRead($partial)
    try {
        $actual = [BitConverter]::ToString($sha512.ComputeHash($stream)).Replace('-', '')
    } finally {
        $stream.Dispose()
        $sha512.Dispose()
    }
    if ($actual -ne $hashes[$Architecture]) {
        throw "The downloaded .NET Desktop Runtime failed its SHA-512 check."
    }
    Move-Item -LiteralPath $partial -Destination $destination
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
} finally {
    if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial }
}
