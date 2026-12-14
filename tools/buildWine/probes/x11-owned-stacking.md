# Unmanaged X11 owned-window stacking

`wine11_x11_unmanaged_stacking.patch` fixes the disappearing SimTower tutorial
with `Managed=N`. Wine's Win32 window order already places the tutorial above
its owner, but the X11 driver raises the owner when focusing it and does not
apply sibling-relative positions. Later Expose events can feed that obsolete
physical order back into Wine's server.

The patch applies the Win32 order to unmanaged X windows, using the preceding
visible Win32 window as an anchor. `XQueryTree` resolves a managed anchor to its
root-level frame. Focusing an unmanaged window preserves its stacking position;
only managed or embedded windows use Expose to reconcile externally controlled
order. It contains no application detection, delays, or changes to SimTower.

Boxedwine must implement `XQueryTree` and sibling-relative `XConfigureWindow`
before using this driver. The engine returns actual X children, including
unmapped and InputOnly windows, in bottom-to-top order. Its stacking operations
do not treat `WM_TRANSIENT_FOR` as X parentage or raise an owner with its popup.
These semantics follow the
[X11 protocol](https://xorg.freedesktop.org/archive/X11R7.7/doc/xproto/x11protocol.html).

## Build and run

Build `x11-owned-stacking.c` as a 32-bit PE without a C runtime. In an x86
Visual Studio developer prompt:

```bat
cl /nologo /W4 /WX /O1 /GS- /Zl x11-owned-stacking.c /Fe:owned.exe /link /NODEFAULTLIB /ENTRY:entry /SUBSYSTEM:WINDOWS /DYNAMICBASE:NO /NXCOMPAT:NO kernel32.lib user32.lib gdi32.lib
```

For Windows 98, use a linker supporting OS/subsystem version 4.0, or set both
PE optional-header version pairs to 4.0 after linking. The probe uses only
Windows 98 APIs, no CRT, and no newer runtime imports. The same executable was
used for Windows 98 and Wine qualification.

Run on an isolated desktop: it creates overlapping windows at (64,64), writes
`C:\stack.log`, and also writes COM1 when available for a headless VM's serial
log. On Wine use a fresh 32-bit prefix on Xvfb without a window manager, disable
Mono/Gecko installation prompts, and set:

```sh
wine reg add 'HKCU\Software\Wine\X11 Driver' /v Managed /t REG_SZ /d N /f
wine reg add 'HKCU\Software\Wine\X11 Driver' /v Decorated /t REG_SZ /d N /f
wine owned.exe
```

Check `drive_c/stack.log` for `RESULT checks=131 failures=0`. In Boxedwine use a
fresh root, the candidate Wine filesystem, 800x600 at 32 bpp, and inspect the
same log under `root/home/username/.wine/drive_c`. The host process exit code
alone is not a sufficient assertion.

The probe checks screen pixels against the Win32 z-order, both inside and
outside the owned popup, and checks that visible owned windows precede their
owners. Cases include popup-before-owner creation, focus, nested and multiple
owned windows, an unrelated window, explicit insert-after, `SWP_NOOWNERZORDER`,
topmost changes, hide/show, `SWP_NOZORDER`, and cross-thread ownership.

## Qualification

On December 13, 2026, the 131-check probe passed on real Windows 98 SE in QEMU,
patched stock Wine 11.0, the patched filesystem-61 Wine 11.0 source, patched
upstream Wine 12.0-rc2, and the candidate Wine/Boxedwine combination on Linux.
Unpatched stock Wine 11.0 failed 39 checks. Native Wine
runs used private Xvfb displays with `Managed=N`; the SimTower tutorial remained
visible in all 21 observations with the patch on Wine 11.0 and 12.0-rc2.

The original SimTower install/play automation passes with the Wine patch and
engine support. An initial full run also passed Diablo II and System Shock 2
unchanged, including the latter's Win98/Indeo installation and XP gameplay.
The final driver repeated the SimTower and System Shock passes. Diablo II hit
an intermittent readme-over-video-test screenshot timeout on that repeat;
a traced repeat passed. Two bounded installer controls per variant gave:
unmodified baseline one pass/one failure, engine-only one pass/one failure,
full candidate two passes. Both baseline failures had the same dialog overlap
as the candidate's failed full run. The controls only reduced the screenshot
timeout to 60 seconds; the original qualification scripts were unchanged.
The separate automation99 recording change now handles either dialog order by
matching Video Test's identifying instructions above the Readme overlap. It
preserves every installer action and all eight screenshot gates. Ten fresh
candidate installs and explicit checks of both orders pass; a full install/play
run also passes with the baseline engine/filesystem61. See the
[automation qualification](../../jenkins/instructions.md) for scope and evidence.

The engine's 922 Windows x64 tests pass in fast mode; the new ABI tests also
pass with safe memory and with linear memory disabled. The independent
`tools/fs_passthrough/x11/tests/query-tree-stacking.c` probe produces identical
tree/order results on Xvfb and Boxedwine for 250 stacking operations.

This fixes physical/logical ordering in the unmanaged driver. It does not claim
identical Win32 policy for every API sequence: Wine and Windows 98 differ when
lowering owner families. `Managed=Y` under Metacity still has mismatches between
Wine order and WM presentation, including before this patch; that mixed mode
is not a passing configuration for this probe. Browser and Vulkan qualification
are not part of these runs. The private candidate driver was built without
Vulkan support; release configure options are unchanged.
