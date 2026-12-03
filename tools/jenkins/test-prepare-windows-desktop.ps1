# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
# Exercises the production decision logic without changing a desktop session.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'prepare-windows-desktop.ps1')

function Get-BoxedwineDesktopSession {
    $index = [Math]::Min($testState.reads++, $testState.snapshots.Count - 1)
    return $testState.snapshots[$index]
}
function Connect-BoxedwineConsoleSession([int]$SessionId) {
    $testState.transfers += $SessionId
    return $testState.exitCode
}
function New-Session([int]$Id, [int]$State, [uint32]$Console, [string]$User = '') {
    [pscustomobject]@{ SessionId = $Id; State = $State; ConsoleId = $Console; ConsoleUser = $User }
}

$cases = @(
    @{ name = 'active console'; before = (New-Session 2 0 2) },
    @{ name = 'active RDP stays connected'; before = (New-Session 2 0 1) },
    @{ name = 'service session'; before = (New-Session 0 4 1); error = '*logged-in desktop*' },
    @{ name = 'initializing session'; before = (New-Session 2 9 1); error = '*not ready*' },
    @{ name = 'disconnected session'; before = (New-Session 2 4 1); after = (New-Session 2 0 2); transfers = 1 },
    @{ name = 'no console attached'; before = (New-Session 2 4 ([uint32]::MaxValue)); after = (New-Session 2 0 2); transfers = 1 },
    @{ name = 'occupied console'; before = (New-Session 2 4 1 'other-user'); error = '*belongs to other-user*' },
    @{ name = 'access denied'; before = (New-Session 2 4 1); exitCode = 5; transfers = 1; error = '*exit code 5*' },
    @{ name = 'still disconnected'; before = (New-Session 2 4 1); after = (New-Session 2 4 2); transfers = 1; error = '*not active on the console*' },
    @{ name = 'different active session'; before = (New-Session 2 4 1); after = (New-Session 3 0 3); transfers = 1; error = '*not active on the console*' },
    @{ name = 'connected outside console'; before = (New-Session 2 4 1); after = (New-Session 2 0 1); transfers = 1; error = '*not active on the console*' }
)
foreach ($case in $cases) {
    $testState = @{ snapshots = @($case.before); reads = 0; transfers = @(); exitCode = [int]$case.exitCode }
    if ($case.after) { $testState.snapshots += $case.after }
    $caught = $null
    try { Initialize-BoxedwineDesktop } catch { $caught = $_.Exception.Message }
    if ($case.error) {
        if (-not $caught -or $caught -notlike $case.error) { throw "$($case.name): expected '$($case.error)', got '$caught'" }
    } elseif ($caught) { throw "$($case.name): $caught" }
    if ($testState.transfers.Count -ne [int]$case.transfers) { throw "$($case.name): incorrect transfer count" }
    if ($testState.transfers.Count -and $testState.transfers[0] -ne $case.before.SessionId) {
        throw "$($case.name): attempted to transfer another session"
    }
    Write-Host "PASS $($case.name)"
}
Write-Host "$($cases.Count) desktop session tests passed."
