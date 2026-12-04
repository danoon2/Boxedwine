# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'stop-windows-automation.ps1')
$testBase = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../tmp'))
$testDirectory = Join-Path $testBase ('automation-cleanup-' + [Guid]::NewGuid().ToString('N'))
$children = @()
New-Item -ItemType Directory -Path $testDirectory | Out-Null
try {
    $fixture = Join-Path $testDirectory 'fixture.exe'
    Add-Type -OutputType ConsoleApplication -OutputAssembly $fixture -TypeDefinition @'
using System;
using System.IO;
using System.Threading;
public static class CleanupFixture {
    public static void Main(string[] args) {
        string root = args[Array.IndexOf(args, "-root") + 1];
        Directory.CreateDirectory(root);
        using (var file = new FileStream(Path.Combine(root, "held.txt"), FileMode.Create, FileAccess.Write, FileShare.None)) {
            File.WriteAllText(Path.Combine(root, "ready"), "ready");
            Thread.Sleep(300000);
        }
    }
}
'@
    $work = Join-Path $testDirectory 'workspace with spaces'
    $neighbor = $work + '-other'
    foreach ($directory in @($work, $neighbor)) {
        New-Item -ItemType Directory -Path $directory | Out-Null
        [IO.File]::WriteAllText((Join-Path $directory 'Jenkinsfile'), '// fixture')
    }
    foreach ($case in @(
        @{ name = 'emulator'; workspace = $work; exe = 'automation\Deploy\WinARM64\Boxedwine_console.exe' },
        @{ name = 'runner'; workspace = $work; exe = 'jdk\java.exe'; java = $true },
        @{ name = 'neighbor'; workspace = $neighbor; exe = 'automation\Deploy\Win64\Boxedwine_console.exe'; preserve = $true },
        @{ name = 'manual'; workspace = $work; exe = 'manual\Boxedwine.exe'; preserve = $true }
    )) {
        $directory = Join-Path $case.workspace 'automation'
        $root = Join-Path $directory "scripts\$($case.name)\root"
        $exe = Join-Path $case.workspace $case.exe
        New-Item -ItemType Directory -Path (Split-Path $exe) -Force | Out-Null
        Copy-Item -LiteralPath $fixture -Destination $exe
        $arguments = @('-automation', (Join-Path $directory "scripts\$($case.name)\play"), '-root', $root,
            '-zip', (Join-Path $directory 'fs\fs.zip'))
        if ($case.java) {
            $arguments = @('-jar', 'bin\BoxedWineRunner.jar', (Join-Path $directory 'fs\fs.zip'),
                (Join-Path $directory 'scripts'), (Join-Path $directory 'Deploy\WinARM64\Boxedwine_console.exe'), '-root', $root)
        }
        $quoted = ($arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
        $child = Start-Process -FilePath $exe -ArgumentList $quoted -WindowStyle Hidden -PassThru
        $children += [pscustomobject]@{ process = $child; name = $case.name; preserve = [bool]$case.preserve; root = $root }
        $deadline = [DateTime]::UtcNow.AddSeconds(15)
        while (-not (Test-Path -LiteralPath (Join-Path $root 'ready')) -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 50 }
        if (-not (Test-Path -LiteralPath (Join-Path $root 'ready'))) { throw "Fixture did not start: $($case.name)" }
    }
    Stop-BoxedwineAutomation $work
    foreach ($child in $children) {
        $child.process.Refresh()
        if ($child.process.HasExited -eq $child.preserve) { throw "Incorrect process selection: $($child.name)" }
        if (-not $child.preserve) {
            $handle = [IO.File]::Open((Join-Path $child.root 'held.txt'), 'Open', 'ReadWrite', 'None')
            $handle.Dispose()
        }
        Write-Host "PASS $($child.name) process selection and lock cleanup"
    }
    # Finish only our deliberately preserved fixture before testing deletion.
    foreach ($child in $children | Where-Object { $_.preserve }) { $child.process.Kill(); $child.process.WaitForExit() }
    # Windows PowerShell's Remove-Item cannot reliably remove installer trees
    # beyond MAX_PATH, even when the files were created successfully by Wine.
    $deep = '\\?\' + (Join-Path $work 'automation\scripts\long-installer\root')
    1..8 | ForEach-Object { $deep += '\' + ('installer-directory-' + $_ + '-' + ('x' * 25)) }
    [void][IO.Directory]::CreateDirectory($deep)
    $longFile = $deep + '\readonly.cab'
    [IO.File]::WriteAllText($longFile, 'fixture')
    [IO.File]::SetAttributes($longFile, [IO.FileAttributes]::ReadOnly)
    if ($longFile.Length -le 260) { throw 'Long-path fixture is too short' }
    Stop-BoxedwineAutomation $work -RemoveDirectory
    if (Test-Path -LiteralPath (Join-Path $work 'automation')) { throw 'Automation tree survived cleanup' }
    if (-not (Test-Path -LiteralPath (Join-Path $neighbor 'automation'))) { throw 'Neighbor workspace was removed' }
    Stop-BoxedwineAutomation $work -RemoveDirectory
    Write-Host 'PASS isolated directory removal and repeated cleanup'
    Write-Host 'PASS long installer paths and read-only files removed'
    $nested = Join-Path $work 'automation\scripts\nested-link'
    New-Item -ItemType Directory -Path (Split-Path $nested) -Force | Out-Null
    New-Item -ItemType Junction -Path $nested -Target (Join-Path $neighbor 'automation') | Out-Null
    $caught = $null
    try { Stop-BoxedwineAutomation $work -RemoveDirectory } catch { $caught = $_.Exception.Message }
    if ($caught -notlike 'Refusing to remove an automation tree containing a link:*') { throw "Expected nested link rejection, got: $caught" }
    [IO.Directory]::Delete($nested)
    if (-not (Test-Path -LiteralPath (Join-Path $neighbor 'automation'))) { throw 'Nested link target was removed' }
    Stop-BoxedwineAutomation $work -RemoveDirectory
    Write-Host 'PASS nested directory link rejected'
    $link = Join-Path $work 'automation'
    New-Item -ItemType Junction -Path $link -Target (Join-Path $neighbor 'automation') | Out-Null
    $caught = $null
    try { Stop-BoxedwineAutomation $work -RemoveDirectory } catch { $caught = $_.Exception.Message }
    if ($caught -ne 'Refusing an automation directory that is a link.') { throw "Expected link rejection, got: $caught" }
    [IO.Directory]::Delete($link)
    if (-not (Test-Path -LiteralPath (Join-Path $neighbor 'automation'))) { throw 'Link target was removed' }
    Write-Host 'PASS linked automation directory rejected'
} finally {
    foreach ($child in $children) {
        if (-not $child.process.HasExited) { $child.process.Kill(); $child.process.WaitForExit() }
        $child.process.Dispose()
    }
    $resolved = (Resolve-Path -LiteralPath $testDirectory).ProviderPath
    if (-not $resolved.StartsWith($testBase + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Test cleanup escaped tmp' }
    # Test fixtures can include long paths even when a cleanup regression fails.
    $extended = '\\?\' + $resolved
    foreach ($file in [IO.Directory]::EnumerateFiles($extended, '*', 'AllDirectories')) {
        [IO.File]::SetAttributes($file, [IO.FileAttributes]::Normal)
    }
    [IO.Directory]::Delete($extended, $true)
}
