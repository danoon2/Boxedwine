# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
$ErrorActionPreference = 'Stop'

if (-not ('Boxedwine.AutomationDesktop' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
namespace Boxedwine
{
    public sealed class DesktopSession
    {
        public int SessionId;
        public int State;
        public uint ConsoleId;
        public string ConsoleUser = "";
    }
    public static class AutomationDesktop
    {
        [DllImport("kernel32.dll")]
        private static extern uint WTSGetActiveConsoleSessionId();
        [DllImport("wtsapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool WTSQuerySessionInformationW(IntPtr server, int session,
            int information, out IntPtr buffer, out int bytes);
        [DllImport("wtsapi32.dll")]
        private static extern void WTSFreeMemory(IntPtr buffer);

        public static DesktopSession Read()
        {
            var result = new DesktopSession();
            result.SessionId = Process.GetCurrentProcess().SessionId;
            result.ConsoleId = WTSGetActiveConsoleSessionId();
            IntPtr buffer;
            int bytes;
            // WTSConnectState = 8, WTSActive = 0, WTSDisconnected = 4.
            if (!WTSQuerySessionInformationW(IntPtr.Zero, result.SessionId, 8, out buffer, out bytes))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            try
            {
                if (bytes < 4) throw new InvalidOperationException("Missing Windows session state.");
                result.State = Marshal.ReadInt32(buffer);
            }
            finally { WTSFreeMemory(buffer); }

            if (result.SessionId != 0 && result.State == 4 &&
                result.ConsoleId != uint.MaxValue && result.ConsoleId != result.SessionId)
            {
                // WTSUserName = 5. Preserve any other logged-in console session, even if locked.
                if (!WTSQuerySessionInformationW(IntPtr.Zero, (int)result.ConsoleId, 5, out buffer, out bytes))
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                try { result.ConsoleUser = bytes >= 2 ? Marshal.PtrToStringUni(buffer) : ""; }
                finally { WTSFreeMemory(buffer); }
            }
            return result;
        }
    }
}
'@
}

function Get-BoxedwineDesktopSession {
    [Boxedwine.AutomationDesktop]::Read()
}

function Connect-BoxedwineConsoleSession([int]$SessionId) {
    $tscon = Join-Path $env:SystemRoot 'System32\tscon.exe'
    if ($env:PROCESSOR_ARCHITEW6432) {
        $tscon = Join-Path $env:SystemRoot 'Sysnative\tscon.exe'
    }
    $messages = & $tscon $SessionId /dest:console 2>&1
    $code = $LASTEXITCODE
    $messages | ForEach-Object { Write-Host $_ }
    return $code
}

function Initialize-BoxedwineDesktop {
    $session = Get-BoxedwineDesktopSession
    if ($session.SessionId -eq 0) {
        throw 'Native graphics automation requires a logged-in desktop. Start the Jenkins agent in that session, not as a Windows service or SSH process.'
    }
    if ($session.State -eq 0) {
        Write-Host "Windows automation desktop session $($session.SessionId) is active."
        return
    }
    if ($session.State -ne 4) {
        throw "Windows automation desktop session $($session.SessionId) is not ready (state $($session.State))."
    }
    if ($session.ConsoleId -ne [uint32]::MaxValue -and
        $session.ConsoleId -ne $session.SessionId -and $session.ConsoleUser) {
        throw "Cannot restore Jenkins session $($session.SessionId): console session $($session.ConsoleId) belongs to $($session.ConsoleUser)."
    }
    Write-Host "Restoring disconnected Jenkins session $($session.SessionId) to the console for native graphics."
    $code = Connect-BoxedwineConsoleSession $session.SessionId
    if ($code -ne 0) {
        throw "Console transfer failed with exit code $code. Run tscon $($session.SessionId) /dest:console from an administrator prompt, then retry automation."
    }
    $after = Get-BoxedwineDesktopSession
    if ($after.SessionId -ne $session.SessionId -or $after.State -ne 0 -or
        $after.ConsoleId -ne $session.SessionId) {
        throw 'Console transfer returned success, but the Jenkins desktop is not active on the console.'
    }
    Write-Host "Windows automation desktop session $($session.SessionId) is active on the console."
}

# Dot-sourcing exposes the functions for tests without transferring a session.
if ($MyInvocation.InvocationName -ne '.') { Initialize-BoxedwineDesktop }
