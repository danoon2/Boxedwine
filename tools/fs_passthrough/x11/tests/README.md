# X11 protocol probes

## Transient stacking and focus

`transient-stacking.c` checks mapped and unmapped `ConfigureWindow(Above)`
requests, independent input focus, rejection of stale focus timestamps, and
hit testing over the owner and popup. Run against an X server without a window manager:

```sh
gcc -m32 -O2 -Wall -Wextra -Werror transient-stacking.c -lX11 -o transient-stacking
xvfb-run -a -s '-screen 0 320x240x24' ./transient-stacking
```

Run the same binary inside Boxedwine with a disposable root, its directory
mounted at `/mnt/probes`, and `-bpp 32 -novideo`. Expect
`TRANSIENT_STACKING checks=18 failures=0` in both cases. The owner stays below
the unrelated window when its transient is raised. A rejected focus request
does not undo that raise. These are core X11 semantics; a separate window
manager can impose policy using the `WM_TRANSIENT_FOR` hint.

See the [X11 protocol's ConfigureWindow and SetInputFocus requests](https://www.x.org/releases/X11R7.7/doc/xproto/x11protocol.html)
and [ICCCM's WM_TRANSIENT_FOR convention](https://www.x.org/releases/X11R7.7/doc/xorg-docs/icccm/icccm.html).
The command-line engine can return 1 after normal shutdown without playback;
use the probe's `TRANSIENT_STACKING` summary to determine its result.

## Window attributes and capture remapping

`window-attributes.c` checks `XGetWindowAttributes` across two display
connections, including parent-relative geometry, client-local visual/screen
pointers, event masks, InputOnly windows, all three map states, remapping with
old UnmapNotify events still queued, and querying a destroyed window.

```sh
gcc -m32 -O2 -Wall -Wextra -Werror window-attributes.c -lX11 -o window-attributes
xvfb-run -a ./window-attributes
```

Run the same binary inside Boxedwine with a disposable root and its directory
mounted at `/mnt/probes`, using `/mnt/probes/window-attributes` as the program.
`-novideo` is sufficient. Expect `WINDOW_ATTRIBUTES checks=58 failures=0` at
both 8-bit and 32-bit color. The regular X11 unit tests also exercise the guest
call, its 92-byte ABI, per-client values, and map/unmap transitions.

The Wine captured-input helper queries the current map state when processing
UnmapNotify. Without this handler, v45 can abort with `x11_GetWindowAttributes`
during Deadlock and Fire Fight installer playback. Their unchanged recordings
passed with the handler implemented. The separate Real Deal installer timeout
requires the event-based handoff in the Wine input-thread patch; see
[`clipcursor-reentrancy.md`](../../../buildWine/probes/clipcursor-reentrancy.md).

## Window backgrounds on map

`map-background.c` covers the first map, an already mapped window, a remap,
and a changed background. Build and compare the same 32-bit binary:

```sh
gcc -m32 -O2 -Wall -Wextra -Werror map-background.c -lX11 -o map-background
xvfb-run -a -s '-screen 0 640x480x24' ./map-background
```

Run it inside Boxedwine with a disposable root, its directory mounted, and
`-bpp 32 -novideo`. Expect `MAP_BACKGROUND checks=4 failures=0`.
Boxedwine previously showed zeroes on the first map and retained the previous
contents on a remap, despite not implementing X11 backing store. Descent 3's
InstallShield wizard reuses a snapshot window, so Next/Back briefly displayed
an unrelated earlier page before Wine repainted it. Initialize the configured
background before making the window visible; normal repainting can still
produce blank intermediate frames.

`map-background-none.c` covers the complementary `Background=None` case.
Compare against an X server without a compositor:

```sh
gcc -m32 -O2 -Wall -Wextra -Werror map-background-none.c -lX11 -o map-background-none
xvfb-run -a -s '-screen 0 640x480x24' ./map-background-none
xvfb-run -a -s '-screen 0 640x480x8' ./map-background-none
```

Run the same probe in Boxedwine with `-novideo` at `-bpp 32` and `-bpp 8`.
Expect `MAP_BACKGROUND_NONE checks=15 failures=0`. It checks preservation of
parent/sibling pixels, sibling descendants, remapping, parent-relative None,
explicit black, InputOnly siblings, negative coordinates, exposures, clear
requests, and children becoming viewable with a mapped ancestor. Existing
screen contents must be copied before publishing the newly mapped subtree;
retaining an old per-window buffer gives black on first map and stale pixels
on remap. This also requires the Wine change removing `CWBackPixel` from
`winex11.drv` to avoid the F-16 installer explicitly requesting black.

The separate [Win32 comparison](../../../buildWine/probes/remap-window.c)
checks background erasing and painting when showing a reused popup:

```sh
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror remap-window.c -lgdi32 -luser32 -o remap-window.exe
```

Run that executable directly on Windows (an optional argument writes a log),
then through `/bin/wine` in a disposable Boxedwine root. On November 17, 2026,
native Windows and Wine 11 inside both original and fixed Boxedwine returned
`before=1428f0 shown=ffffff after=46b41e paints_during_show=0 erases_during_show=1`.
The X11 probe catches the defect before Wine's erase/paint completes; the Win32
probe verifies that the Windows-level behavior is preserved.

## Monochrome cursors

Tropico's demo creates a monochrome cursor. Wine's X11 driver first looks up
the depth-1 pixmap format to upload it. Boxedwine previously listed only formats
with screen visuals, omitting depth 1; Wine therefore returned without defining
the cursor. `monochrome-cursor.c` exercises that enumeration and the bitmap
upload/readback with an odd width, padded rows and a nonzero hotspot.

```sh
gcc -m32 -O2 -Wall -Wextra -Werror monochrome-cursor.c -lX11 -o monochrome-cursor
xvfb-run -a ./monochrome-cursor
```

Run the same executable inside Boxedwine with a disposable root, the probe's
directory mounted at `/mnt/probes`, and `/mnt/probes/monochrome-cursor` as the
program. `-novideo` suffices for this protocol test. On November 13, 2026, Xvfb
and the fixed Windows x64 engine reported `MONOCHROME_CURSOR failures=0`; the
original Windows engine reported one failure, `depth-1 formats=0`.

The SDL backend also now converts source and mask pixels into the actual cursor
image. Transparency follows the mask, so black cursors remain visible and an
absent mask is fully opaque, as specified by
[XCreatePixmapCursor](https://xorg.freedesktop.org/archive/X11R7.5/doc/man/man3/XCreateFontCursor.3.html).
`make -C project/linux test-native-input` checks the pixels passed to SDL,
foreground/background colors, partial-byte widths, row padding, hotspot,
transparent and unmasked cursors, shared source/mask, caching, pixmap lifetime,
and the existing forced-visible setting. These tests and the existing mouse
capture tests pass. The user confirmed the corrected cursor during native
Tropico gameplay. This is an engine change; filesystem 35 remains unchanged.

## Tiled and stippled rectangle fills

`pattern-fill.c` checks the brush operations used when Robot City exits and Wine
draws its debugger/error window. Build a 32-bit client and run the same binary
against an isolated Xvfb server and the Boxedwine filesystem's Xlib bridge:

```sh
gcc -m32 -O2 -Wall -Wextra -Werror pattern-fill.c -lX11 -o pattern-fill
xvfb-run -a -s '-screen 0 640x480x24' ./pattern-fill
xvfb-run -a -s '-screen 0 640x480x8' ./pattern-fill
```

Inside Boxedwine, use a disposable root, mount the binary's directory, and run
`/mnt/probes/pattern-fill` with `-bpp 8` and `-bpp 32`. `-novideo` is sufficient;
keep the native UI engine's stdin open until it exits. Expect
`RESULT checks=560 failures=0` in each run.

The probe covers all four fill styles, a non-square pattern, positive and
negative tile origins, negative rectangle coordinates, clip rectangles,
`GXxor` and plane masks, and pattern lifetime after `XFreePixmap`. The original
Windows engine panicked on the first tiled 8-bit fill and even on a solid
32-bit fill with a previously configured tile. On October 25, 2026, the fixed
engine and Xvfb passed all 560 checks at both tested depths. Native X11 tests
also cover 1/8/16/32-bit storage, all 16 raster operations, row padding, empty
clips, and offscreen rectangles.

This is an engine fix; the Wine filesystem does not need rebuilding for it.

The initiating Robot City exception is separate: its null-view cleanup calls
`CopyRect16` with source `0000:0018`. The executable explicitly selects its
NULL branch, then still adds 0x18 to that NULL argument. Wine 11's Win16
implementation dereferences it without validating the pointer. This establishes
the failing call. Native Windows 3.1 registers a `__GP` handler around that copy
and safely returns when the pointer faults. The
[Win16 comparison probe](../../../buildWine/probes/copyrect16.md) documents the
native results and Wine fix. Keep the game executable unmodified while testing.

## Focus

`focus.c` exercises the Xlib interface directly, independently of Wine. Build a
32-bit binary against ordinary Linux Xlib and run that **same binary** against a
real X server and inside Boxedwine, where the filesystem supplies Boxedwine's
Xlib bridge:

```sh
gcc -m32 -O2 -Wall focus.c -lX11 -o focus-probe
DISPLAY=:197 ./focus-probe
DISPLAY=:197 ./focus-probe extended
```

Use an isolated X server such as Xvfb for the reference run. The probe creates
small override-redirect windows and changes focus; do not run it on a desktop
where that would interrupt other applications. It does not need a window
manager. Inside Boxedwine, mount the directory containing the binary and launch
it as a Linux executable. When using the desktop UI's engine directly through
a subprocess, keep its stdin pipe open; that engine exits if its launcher
disconnects.

The expected result is `RESULT checks=12 failures=0`. Checks cover:

- Nonlinear focus events between sibling windows.
- Inferior/ancestor focus events between a parent and child.
- Focus restoration after hiding the focused window or its ancestor.
- `RevertToParent`, `RevertToNone`, and `RevertToPointerRoot`.
- Focus restoration after destroying the focused window.
- Rejection of stale and future focus timestamps.
- Rejection of a focus request targeting an unmapped window.

Passing an argument runs 15 additional checks, for a total of 27. These compare
complete event sequences through multiple ancestors, transitions to and from
None/PointerRoot, event ordering on unmap, same-window requests, invalid
reversion, preserved timestamps on automatic reversion, destruction of an
ancestor, and notifications to descendants containing the pointer. The pointer
check moves its test window beneath the queried pointer position, so it does
not depend on the host honoring a second cursor warp while unfocused.

The hidden-window check verifies focus state, not asynchronous X error delivery;
Boxedwine's bridge currently returns X errors directly. The timestamp fixture
uses `XInternAtoms`, since Boxedwine does not implement singular `XInternAtom`.

Protocol reference: [SetInputFocus and input focus events](https://xorg.freedesktop.org/releases/X11R7.7/doc/xproto/x11protocol.html).

On October 13, 2026, the same binary passed all 12 checks on Xvfb 21.1.12 and
failed all 12 on the original Windows x64 Boxedwine engine. These are checks of
several related implementation gaps, not 12 independent root causes. The probe
passes all 12 after the focus fixes. The extended run passes all 27 on both
the corrected Boxedwine engine and Xvfb.

## Popup activation

`map-focus.c` checks the window-manager activation handshake separately from
core X11 focus reversion. Build the same 32-bit client for both environments:

```sh
gcc -m32 -O2 -Wall -Wextra -Werror map-focus.c -lX11 -o map-focus
xvfb-run -a ./map-focus
```

Inside Boxedwine, mount the binary's directory and run
`/mnt/probes/map-focus boxedwine` with a disposable root and `-novideo`.
Keep the engine's stdin open until it exits. The argument enables checks for
Boxedwine's built-in window-manager handshake; bare Xvfb has no window manager
and should not send those messages. Expect `RESULT checks=12 failures=0`.

Both environments check that mapping/reopening an override-redirect popup
advertising `WM_TAKE_FOCUS` sends no activation message and leaves its owner's
focus alone. Tests also cover changing override-redirect after creation,
children, windows without the protocol, repeated maps, explicit client focus,
and activation of normal windows and transient dialogs after `MapNotify`.

Cinebench R11.5 exposed this regression: clicking File briefly displayed its
menu, then an unsolicited `WM_TAKE_FOCUS` activated the popup and dismissed it.
The handshake introduced in `23b8d8f7` for Alice also applied to override-redirect
windows. These windows bypass window-manager activation, as described by
[ICCCM Pop-up Windows](https://www.x.org/releases/current/doc/xorg-docs/icccm/icccm.html#Pop_up_Windows).
`requestFocusWindow` now excludes them while leaving explicit `XSetInputFocus`
and managed-window activation available.

On November 1, 2026, Xvfb passed all 12 checks. The Windows x64 engine with both
pending branches (`65df440e1` and `3ef75372b`) failed three popup checks before
the guard and passed all 12 afterward. The existing extended focus probe also
passed all 27 checks. Ten native X11/SDL checks, including dialog-owner focus
restoration, and the pending OpenGL branch's three memory tests passed.
Cinebench's File and Help menus remained open; Preferences could be selected
and closed with focus returning to the main window, and clicking outside
dismissed the popup normally. This is an engine fix and does not require a Wine
filesystem rebuild.

## Closing a display while it owns mouse capture

`capture-close.c` exercises the shutdown path used by the 3DMark2001 SE
installer. Build a 32-bit client as above:

```sh
gcc -m32 -O2 -Wall -Wextra capture-close.c -lX11 -o capture-close
```

Mount its directory and run `/mnt/probes/capture-close` inside a **display-enabled**
Boxedwine engine. Keep the engine's stdin open and impose a 15-second timeout;
`-novideo` skips the native cursor update that exposes the deadlock. Use a
disposable root, since the test repeatedly grabs the pointer. Success is
`RESULT checks=20 failures=0` followed by natural engine shutdown.

The Windows Jenkins build 101 hung at `CLOSE iteration=0`. `closeDisplay` held
`grabbedMutex` while `ungrabPointer` waited for a cursor update on the SDL
thread; that thread was waiting for the same mutex to refresh confinement.
Removing the outer lock lets `ungrabPointer` manage its own lock scope. The
rebuilt Windows engine passes all 20 cycles and exits normally.
The full 3DMark2001 SE installer also completed texture conversion, released
capture, and exited naturally with code 0 after Finish using the rebuilt engine
and a fresh Wine root.

## GDI cursor and animation timing

On Windows, also check AoE's transition from a 1024x768 desktop to its 800x600
menu with the CD-ROM status bar enabled. The whole menu, including Exit, and the
status bar must remain visible. Commit `75225285f` (October 24, 2026) introduced
native child-window embedding for the status bar. SDL's Windows resize path
still passed `HWND_NOTOPMOST` to `SetWindowPos` for that child, so its native
client stayed at 1024x768 while SDL and the outer host switched to 800x600. The
800x600 rendered image was stretched into the larger child and clipped by its
parent. Boxedwine's `sdlStatusBarSetWindowSize` now applies the embedded guest's
native size with `SWP_NOZORDER` immediately after SDL updates its dimensions,
before event pumping can replace them with the stale native size. Software,
Windows OpenGL, and Vulkan guest resize paths use this helper. SDL's source
remains unchanged, and this does not require a Wine filesystem rebuild.

After building the Release native runtime, run
`tools/testing/test_windows_embedded_resize.ps1` from the repository root. It reuses the
engine objects to exercise production embedding and resizing. Checks compare
SDL dimensions with Win32 `GetClientRect` before and after event pumping,
covering shrink, growth, repeated sizes, ordinary versus embedded windows,
software/OpenGL drawables, GL context retention, and the status-bar host size.
The expected result is `RESULT checks=198 failures=0`. On October 25, 2026,
running `tmp/windows-embedded-resize/x64/resize.exe --raw-sdl` bypassed the helper
and reproduced 22 failures with the same unmodified SDL library; using the
helper passed all 198. The rebuilt Windows x64 engine also displayed the
complete AoE menu and status bar.

Run the Age of Empires demo with Wine's GDI renderer, start a game, and open its
in-game menu to pause animation. Move the mouse continuously over the menu;
also check moving and clicking in active gameplay. The cursor should continue
updating smoothly in both cases. Use physical mouse or trackpad motion for this
check; automation that only sends endpoints does not reproduce it. Also open
the new-player dialog and type a name: its GDI edit box must remain opaque and
readable. OpenGL does not provide equivalent behavior for this dialog.

Also fire shots in Bang! Bang! and verify that the projectile remains visible
throughout its flight and moves at the original speed. Test on both Mac and
Windows. Deferring `XFlush` presentations to the normal 16 ms interval improved
Age of Empires' cursor, but made Bang! Bang!'s shots run too quickly to see.
Presenting only dirty images immediately also failed this check: Bang! Bang!
repeatedly flushes GC setup requests before Wine uploads the projectile pixels.

The current policy preserves immediate presentation after all requests except
a small set of input-polling calls. Input-only and empty flushes use the normal
presentation interval. This avoids forcing redundant frames while Wine polls
its two X displays, without limiting drawing-related flushes or dropping input.
The flag is shared across displays and threads because presentation covers the
whole desktop. The periodic redraw fallback remains in place for apps such as
BassTour that otherwise miss popup updates.

`flush-state.cpp` replays request sequences observed in both games against the
production policy. Build and run it natively from the repository root:

```sh
clang++ -std=c++17 -Wall -Wextra -Werror tools/fs_passthrough/x11/tests/flush-state.cpp -o /tmp/x11-flush-state
/tmp/x11-flush-state
```

The expected result is `RESULT checks=415 failures=0`. It checks repeated
input-only flushes, GC-only animation steps, drawing followed by input polling,
window changes, and a final update before idle. These checks guard the request
classification; the game checks above are still needed to verify visual timing.

## Pointer hit testing

`pointer.c` checks owned popup hit testing using `XTranslateCoordinates`, which
uses the same Boxedwine window lookup as mouse events. It queries fixed points
without moving the host pointer. Build and run the same 32-bit binary on an
isolated X server and inside Boxedwine as described above:

```sh
gcc -m32 -O2 -Wall -Wextra pointer.c -lX11 -o pointer-probe
DISPLAY=:197 ./pointer-probe
```

The expected result is `RESULT checks=17 failures=0`. Checks cover popup edges,
points outside popups, nested popups extending beyond their owners, children of
those popups, ordinary children clipped by their parents, overlapping windows,
and hidden or destroyed popups. The query destination is chosen so the expected
hit is an immediate child, as required by `XTranslateCoordinates`.

This reproduces the SimTower demo input bug: selecting Lobby changed the
placement outline, but ground clicks went to the tutorial popup even outside
its rectangle. A transient relationship affects stacking, not pointer capture.
The fix must still allow popups outside their owners' rectangles, which was
needed by Nitemare3D and BassTour.

On October 13, 2026, the probe passed all 17 checks on Xvfb 21.1.12. The Windows
x64 Boxedwine engine failed 12 before the hit-test fix and passed all 17 after
it; the extended focus probe also continued to pass all 27 checks.
The rebuilt engine also allowed lobby placement in the installed SimTower demo:
funds decreased and the tutorial advanced to building offices. This change is
in Boxedwine's X11 implementation and does not require another Wine patch.

## Polygon fills

`polygon-fill.c` compares complete pixel checksums for 640 cases: convex,
concave, self-intersecting and repeated paths; both fill rules and coordinate
modes; negative/extreme coordinates; solid/tile/stipple brushes; clipping; and
XOR with a plane mask. This covers `XFillPolygon`, reached when Wine draws its
Robot City crash dialog.

```sh
gcc -m32 -O2 -Wall -Wextra -Werror polygon-fill.c -lX11 -o polygon-fill
xvfb-run -a -s '-screen 0 800x600x24' ./polygon-fill > reference.log
```

Run the same binary in Boxedwine with `-bpp 8` and `-bpp 32`, mounting its
directory as described above. Compare all `CASE` lines, not just the final
count. On October 25, 2026, every checksum matched Xvfb at both depths.

## Dashed lines

`dashed-line.c` exercises `XSetDashes` and horizontal/vertical line rendering,
including odd and even patterns, nonzero offsets, reversed and clipped lines,
both dashed styles, end caps, XOR, and plane masks. Compile it like the polygon
probe and run on Xvfb and Boxedwine at 8 and 32 bits. The expected result is
`RESULT checks=69312 failures=0`; all three runs passed on October 25, 2026.
Native tests also check rejection of empty/zero-length patterns without changing
the GC. This covers the next panic in Wine's debugger after polygon fills.

## Query tree and sibling stacking

`query-tree-stacking.c` compares actual parent/child order with a real X server.
It includes unmapped and InputOnly children, reparenting, transient hints,
empty trees, all five stack modes, explicit siblings, border overlap and moves
in the same request. The 250 deterministic operations must produce identical
`TREE` lines on Xvfb without a window manager and Boxedwine. Both runs must end
with `RESULT failures=0`.

```sh
gcc -m32 -O2 -Wall -Wextra -Werror query-tree-stacking.c -lX11 -o query-tree-stacking
DISPLAY=:198 ./query-tree-stacking > reference.log
boxedwine -root /tmp/query-tree-root -zip /path/to/Wine.zip \
  -mount "$PWD" /mnt/probes -bpp 32 -nosound -novideo \
  /mnt/probes/query-tree-stacking > boxedwine.log
diff <(rg '^(TREE|RESULT)' reference.log) <(rg '^(TREE|RESULT)' boxedwine.log)
```

On December 13, 2026, all 257 output markers matched. The existing
`transient-stacking.c` probe also passed all 18 checks, including the rule that
raising a transient does not raise its owner. These are core X11 semantics;
Windows owned-window policy belongs in Wine's driver.

## Keyboard delivery

`keyboard.c` tests actual key delivery, including startup focus, rejection of a
focus request for a hidden window, and focus reversion after unmap/destroy.
It also covers pointer descendants of the focus window, propagation stopping
at focus, independent press/release selection, None, and PointerRoot.

On an isolated Xvfb display, use XTEST to inject input (the reference binary
needs `libXtst.so.6` at runtime):

```sh
gcc -O2 -Wall -Wextra keyboard.c -lX11 -ldl -o keyboard-reference
DISPLAY=:198 ./keyboard-reference reference
gcc -m32 -O2 -Wall -Wextra keyboard.c -lX11 -ldl -o keyboard-probe
```

Run the 32-bit probe inside a recorder-enabled Boxedwine build:

```sh
python run_keyboard.py /path/to/Boxedwine /path/to/TinyCore15Wine11.0.zip /path/to/keyboard-probe /path/to/isolated-output
```

The runner generates small readiness markers and a recording. Each marker
gates a key press/release through the native input path; a subsequent mouse
event lets the probe finish checks that expect no keyboard events. It does
not substitute `XSendEvent` for real input or rely on sleeps for readiness.
Expected result: `RESULT checks=13 failures=0`.

These checks cover Jenkins build 15's AoE and AbiWord failures. AoE's early
request to focus a hidden window was correctly rejected, but the initial
None focus then discarded its player-name input. AbiWord reverted focus to
the explicit root after closing a window, and key delivery failed to start
at the pointer descendant. Initialize focus to PointerRoot as Xvfb does and
honor the focus subtree when routing keys; keep rejecting hidden windows.

## Display gamma ramps on Windows OpenGL

`../Xxf86vm.c` exposes 256-entry, 16-bit RGB ramps through Boxedwine's X11
bridge. The Windows OpenGL presenter applies the ramp in a private GL context,
leaving guest framebuffer pixels and the host monitor gamma unchanged. Other
backends report the extension as unavailable. XRandR still owns display modes;
this library implements ramp control, not scalar gamma or VidMode mode changes.

Build with `../build.sh`, or build only the new library:

```sh
gcc -Wall -Werror -Wno-return-type -fPIC -m32 -march=i586 -shared \
  -Wl,-soname,libXxf86vm.so.1 ../Xxf86vm.c -o libXxf86vm.so.1 -lX11
```

For a loose application test, put it at `/usr/lib/libXxf86vm.so.1` inside the
application's root overlay. Merely adding it under `/usr/local/lib` to an
existing filesystem does not update `ld.so.cache`, so Wine may not find it.
Starting with filesystem 31,
`tools/buildWine/build_x11_base.py` installs it in the base at
`/usr/local/lib/libXxf86vm.so.1` and rebuilds the guest loader cache. Both Wine
variants inherit it, including its source, license and build identity. The library probes the existing
`XQueryExtension` ABI before calling new callbacks, so older engines report no
support instead of receiving unknown callback numbers.

Run `tools/testing/test_windows_opengl_fullscreen.ps1` on Windows. Its checks include
independent RGB curves, identity restoration, owner isolation, legacy/core GL,
guest readback and GL state, and host presentation pixels.

Compile `tools/buildWine/probes/display-gamma.c` with
`i686-w64-mingw32-gcc -O2 -Wall display-gamma.c -lgdi32 -o display-gamma.exe`
and run it in Wine inside the updated engine and filesystem. It checks the
initial identity ramp, nonlinear round trip, explicit restore, and restoration
after a child exits without resetting its ramp. Wine can signal its Windows
process handle before Unix teardown; that final check polls with a two-second
limit. Expected: `PASS exiting gamma owner restored identity` and
`DISPLAY_GAMMA_PASS failures=0`. It refuses native Windows execution so it
cannot change the real desktop's gamma.

`BOXEDWINE_TRACE_GAMMA=1` on the host logs ramp sample values. Sims 3 World
Adventures requests a nonlinear fullscreen ramp that Wine estimates at exponent
0.396, and restores identity on focus loss. Verify the focused fullscreen game
against native Windows, including the town and the welcome bubble's gradients.
