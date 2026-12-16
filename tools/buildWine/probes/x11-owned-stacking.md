# Unmanaged X11 owned-window stacking

`wine11_x11_unmanaged_stacking.patch` keeps the SimTower tutorial and The Real
Deal's installer visible with `Managed=N`. It covers two parts of Wine 11.

* When a hidden popup acquires an owner above it, `SWP_NOZORDER` can leave the
  popup behind the owner on show. The server moves the popup immediately above
  its owner only if the pair is inverted. Unrelated windows above the owner
  keep their positions.
* In The Real Deal, an X mouse move queued for the background can arrive
  after the server shows the popup but before X maps it. Using the old target
  to update the server's order raises the background above the popup. The
  X11 driver still delivers the input. Only managed or embedded windows use
  mouse and Expose events to reconcile externally controlled stacking.

The driver anchors an unmanaged X window below its preceding visible Win32
sibling. `XQueryTree` resolves a managed anchor to its root-level frame.
Focusing an unmanaged window preserves its stacking position so the SimTower
owner cannot cover its tutorial.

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
Windows 98 APIs, no CRT, and no newer runtime imports.

Run on an isolated desktop: it creates overlapping windows at (64,64), writes
`C:\stack.log`, and also writes COM1 when available for a headless VM's serial
log. On Wine use a fresh 32-bit prefix on Xvfb without a window manager, disable
Mono/Gecko installation prompts, and set:

```sh
wine reg add 'HKCU\Software\Wine\X11 Driver' /v Managed /t REG_SZ /d N /f
wine reg add 'HKCU\Software\Wine\X11 Driver' /v Decorated /t REG_SZ /d N /f
wine owned.exe
```

Check `drive_c/stack.log` for `RESULT checks=138 failures=0`. In Boxedwine use a
fresh root, the candidate Wine filesystem, 800x600 at 32 bpp, and inspect the
same log under `root/home/username/.wine/drive_c`. The host process exit code
alone is not a sufficient assertion.

The probe checks screen pixels against the Win32 z-order, both inside and
outside the owned popup, and checks that visible owned windows precede their
owners. Cases include popup-before-owner creation, focus, nested and multiple
owned windows, an unrelated window, explicit insert-after, `SWP_NOOWNERZORDER`,
topmost changes, hide/show, `SWP_NOZORDER`, and cross-thread ownership.

The last case positions hidden B below A, brings unrelated D to the top, then
assigns A as B's owner and shows B with `SWP_NOZORDER | SWP_NOACTIVATE`.
Expect `DBA` from top to bottom, then `BA` after hiding D. Check both states
because raising the popup above all other windows would also reveal it.

### Replay a stale mouse event

On a private Xvfb display, repeat the native Wine test with `python3-xlib`.
Set `WINEPREFIX` and move any previous `stack.log` aside before starting.
Run the helper on the same display as Wine. It sends one
`MotionNotify` to A at a point now covered by B during the focus check.

```sh
log="$WINEPREFIX/drive_c/stack.log"
wine owned.exe &
pid=$!
python3 x11-owned-stacking-motion.py "$log"
wait "$pid"
tail -n 1 "$log"
```

The helper must report sending the event, the focus check must still show
`BA`, and the result must be `RESULT checks=138 failures=0`. The published
driver can show `AB` while the sampled pixel still belongs to B. This
explains why a screenshot alone cannot establish the input order.

## Wine 11 qualification on December 14, 2026

The release/26R2 filesystem 62 failed the two new ownership checks with
`DAB` and `AB`. Replacing only `opt/wine/bin/wineserver` and
`opt/wine/lib/wine/i386-unix/winex11.so` in private copies of the main and
web filesystems gave 138 passes in each on Linux x64 Boxedwine. On Xvfb the
filesystem 62 server and driver failed 11 checks with stale mouse input.
The revised pair passed all 138 with and without that event.

With those private copies, the release/26R2 build 12 runners and unchanged automation99 scripts,
Real Deal, SimTower and Diablo II passed installation and play on Linux x64
and in Chrome on Apple M4. The Linux browser runs covered ST, JIT, MT and
MT-JIT on the main filesystem and ST on the web filesystem. The M4 covered
ST for all three and JIT for Real Deal. Including repeats, all 26 browser
runs and three native runs passed on the first attempt. The original M4 Pro
worker was not rerun.

Both packaged revision 63 ZIPs passed all three apps on Linux x64 natively
and in all four browser modes. On Apple M4 the full ZIP stalled once at
Diablo II's Readme prompt in ST. A revision 62 control produced the same
failure image byte for byte. Both fresh revision 63 repeats passed. The
web ZIP passed all three apps in ST. Real Deal passed ST and JIT on the full
ZIP. See `tmp/filesystem-v63-release/qualification.json` for the individual runs.

Stock Wine 11.0 and [12.0-rc2](https://www.winehq.org/news/2026121101)
produced identical logs with 41 failures each under `Managed=N`, without
the injected event. [WineHQ bug 44181](https://bugs.winehq.org/show_bug.cgi?id=44181)
describes the focus problem. Wine 12 still
[raises the focused X window](https://github.com/wine-mirror/wine/blob/wine-12.0-rc2/dlls/winex11.drv/event.c#L460-L487)
and [skips sibling placements](https://github.com/wine-mirror/wine/blob/wine-12.0-rc2/dlls/winex11.drv/window.c#L2172-L2182).
It [moved mouse-driven ordering into the server](https://github.com/wine-mirror/wine/blob/wine-12.0-rc2/server/queue.c#L2220-L2227).
Revisit that path when porting this Wine 11 patch.

## Earlier qualification on December 13, 2026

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
