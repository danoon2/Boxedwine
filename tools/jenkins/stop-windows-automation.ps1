# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
param([string]$Workspace = $env:WORKSPACE, [switch]$RemoveAutomation)
$ErrorActionPreference = 'Stop'

if (-not ('Boxedwine.AutomationCommandLine' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
namespace Boxedwine {
    public static class AutomationCommandLine {
        [DllImport("shell32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr CommandLineToArgvW(string command, out int count);
        [DllImport("kernel32.dll")]
        private static extern IntPtr LocalFree(IntPtr memory);
        public static string[] Split(string command) {
            if (String.IsNullOrEmpty(command)) return new string[0];
            int count;
            IntPtr block = CommandLineToArgvW(command, out count);
            if (block == IntPtr.Zero) throw new System.ComponentModel.Win32Exception();
            try {
                string[] result = new string[count];
                for (int i = 0; i < count; i++)
                    result[i] = Marshal.PtrToStringUni(Marshal.ReadIntPtr(block, i * IntPtr.Size));
                return result;
            } finally { LocalFree(block); }
        }
    }
}
'@
}

function Get-AutomationAbsolutePath([string]$Value) {
    if (-not $Value -or -not [IO.Path]::IsPathRooted($Value)) { return '' }
    try { return [IO.Path]::GetFullPath($Value).TrimEnd('\', '/') } catch { return '' }
}

function Test-AutomationChildPath([string]$Value, [string]$Parent) {
    $path = Get-AutomationAbsolutePath $Value
    return $path.StartsWith($Parent + '\', [StringComparison]::OrdinalIgnoreCase)
}

function Get-AutomationProcessKind($Process, [string]$Directory) {
    $executables = @('Win32\Boxedwine.exe', 'Win64\Boxedwine_console.exe', 'WinARM64\Boxedwine_console.exe') |
        ForEach-Object { Join-Path $Directory "Deploy\$_" }
    $arguments = [Boxedwine.AutomationCommandLine]::Split($Process.CommandLine)
    $paths = @($arguments | ForEach-Object { Get-AutomationAbsolutePath $_ })
    $filesystem = Join-Path $Directory 'fs\fs.zip'
    $scripts = Join-Path $Directory 'scripts'
    $performance = Join-Path $Directory 'perfScripts\cinebench'
    if ($Process.Name -in @('java.exe', 'javaw.exe')) {
        $jar = [Array]::IndexOf($arguments, '-jar')
        if ($jar -lt 0 -or $jar + 1 -ge $arguments.Count -or
            [IO.Path]::GetFileName($arguments[$jar + 1]) -ne 'BoxedWineRunner.jar') { return '' }
        if ($paths -contains $filesystem -and ($paths -contains $scripts -or $paths -contains $performance) -and
            @($executables | Where-Object { $paths -contains $_ }).Count) { return 'runner' }
        return ''
    }
    if ($executables -notcontains (Get-AutomationAbsolutePath $Process.ExecutablePath) -or $paths -notcontains $filesystem) { return '' }
    $play = [Array]::IndexOf($arguments, '-automation')
    $root = [Array]::IndexOf($arguments, '-root')
    if ($play -lt 0 -or $root -lt 0 -or $play + 1 -ge $arguments.Count -or $root + 1 -ge $arguments.Count) { return '' }
    foreach ($parent in @($scripts, $performance)) {
        if ((Test-AutomationChildPath $arguments[$play + 1] $parent) -and
            (Test-AutomationChildPath $arguments[$root + 1] $parent) -and
            [IO.Path]::GetFileName($arguments[$root + 1]) -eq 'root') { return 'emulator' }
    }
    return ''
}

function Stop-BoxedwineAutomation([string]$WorkspacePath, [switch]$RemoveDirectory) {
    $resolved = (Resolve-Path -LiteralPath $WorkspacePath -ErrorAction Stop).ProviderPath
    if (-not (Test-Path -LiteralPath (Join-Path $resolved 'Jenkinsfile') -PathType Leaf)) {
        throw 'Expected a Jenkins workspace containing Jenkinsfile.'
    }
    $directory = [IO.Path]::GetFullPath((Join-Path $resolved 'automation'))
    if (-not (Test-AutomationChildPath $directory $resolved)) { throw 'Automation directory escaped the workspace.' }
    if ((Test-Path -LiteralPath $directory) -and
        ((Get-Item -LiteralPath $directory -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Refusing an automation directory that is a link.'
    }
    # An aborted Windows batch can leave Java alive and still launching children.
    # Stop matching runners first, then enumerate their emulators afresh.
    foreach ($kind in @('runner', 'emulator')) {
        foreach ($candidate in (Get-CimInstance Win32_Process -Filter "Name='java.exe' OR Name='javaw.exe' OR Name='Boxedwine.exe' OR Name='Boxedwine_console.exe'")) {
            if ((Get-AutomationProcessKind $candidate $directory) -ne $kind) { continue }
            $process = Get-Process -Id $candidate.ProcessId -ErrorAction SilentlyContinue
            if (-not $process) { continue }
            try {
                # Retain the handle and verify creation time before terminating it.
                # A recycled PID must never select an unrelated process.
                [void]$process.Handle
                if ([Math]::Abs(($process.StartTime.ToUniversalTime() - $candidate.CreationDate.ToUniversalTime()).TotalMilliseconds) -ge 1) {
                    throw "Automation process identity changed: $($candidate.ProcessId)"
                }
                Write-Host "Stopping workspace automation $kind PID $($candidate.ProcessId)."
                $process.Kill()
                if (-not $process.WaitForExit(10000)) { throw "Automation process did not stop: $($candidate.ProcessId)" }
            } finally { $process.Dispose() }
        }
    }
    if ($RemoveDirectory -and (Test-Path -LiteralPath $directory)) {
        # Wine installers can create paths beyond MAX_PATH. Windows PowerShell
        # 5.1 cannot reliably enumerate or remove them through its file provider.
        # Use extended paths for both the link check and the actual removal.
        $extended = if ($directory.StartsWith('\\')) { '\\?\UNC\' + $directory.Substring(2) } else { '\\?\' + $directory }
        $root = New-Object IO.DirectoryInfo($extended)
        $pending = New-Object 'Collections.Generic.Stack[IO.DirectoryInfo]'
        $readOnly = New-Object 'Collections.Generic.List[IO.FileSystemInfo]'
        $pending.Push($root)
        if ($root.Attributes -band [IO.FileAttributes]::ReadOnly) { $readOnly.Add($root) }
        while ($pending.Count) {
            foreach ($item in $pending.Pop().EnumerateFileSystemInfos()) {
                if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                    throw "Refusing to remove an automation tree containing a link: $($item.FullName)"
                }
                if ($item.Attributes -band [IO.FileAttributes]::ReadOnly) { $readOnly.Add($item) }
                if ($item -is [IO.DirectoryInfo]) { $pending.Push($item) }
            }
        }
        # Preserve the existing Force behavior, after checking the entire tree.
        foreach ($item in $readOnly) { $item.Attributes = $item.Attributes -band (-bnot [IO.FileAttributes]::ReadOnly) }
        [IO.Directory]::Delete($extended, $true)
        if ([IO.Directory]::Exists($extended)) { throw 'Previous automation directory was not removed.' }
    }
}

if ($MyInvocation.InvocationName -ne '.') {
    Stop-BoxedwineAutomation $Workspace -RemoveDirectory:$RemoveAutomation
}
