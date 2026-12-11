# Surface exposure before painting

`surface-first-expose.c` checks that X11 exposure does not submit untouched
white allocation filler as application output. The window class has no
background brush and acknowledges `WM_ERASEBKGND`. The probe deliberately
processes driver events without dispatching `WM_PAINT`, as a busy application
can do during an InstallShield dialog transition.

Build with:

```sh
i686-w64-mingw32-gcc -O2 -Wall -Wextra surface-first-expose.c \
    -o surface-first-expose.exe -lgdi32
```

Run under Wine 11 on an isolated X11 display without a compositor, or under
Boxedwine with the matching Wine 11 patches. The test takes over a small area
of the display, reads screen pixels, and returns nonzero on failure. It exits
77 on native Windows because its cached-surface restoration assertions are
specific to Wine.

The 30 checks cover first exposure, deliberate white painting, partial first
painting, separately submitted rectangles, cover/uncover, growth and shrink,
window shapes, opaque layered windows, framed client origins, RTL painting,
and a partly offscreen window. After uncovering an untouched gap, either
retained pixels or an application repaint request is accepted. Boxedwine may
retain those pixels without issuing an X11 Expose; Xvfb can discard them.

## Fix and scope

`wine11_unpainted_surface_expose.patch` records the regions successfully
submitted by normal surface drawing. An exposure restores only recorded
regions, without expanding pending drawing bounds or forcing pending drawing
to flush early. It invalidates the remainder for application painting.
Disjoint recorded rectangles are restored separately so their intervening
gaps are not uploaded.

The earlier `has_flushed` experiment was insufficient: a small first paint
made the entire surface eligible for restoration. In native Wine 11/Xvfb,
the expanded probe fails four checks with that version. With region tracking,
all 30 pass in native Wine 11/Xvfb and Boxedwine at 32 bpp (2026-12-10).

Two complete F-16 Welcome/License Next/Back cycles also recorded zero white
uploads or draws at the instrumented dialog sample with the final patch.
The original white-flash control recorded four in the same four transitions.
An intermediate region prototype forced pending drawing to flush during
exposure; it reintroduced white uploads on Back despite passing the synthetic
probe. The final patch preserves normal pending-drawing flush timing. Keep
the installer transition check as well as the synthetic probe when changing
this logic.

This retains Wine's white allocation initialization, its normal GDI dirty
rectangle aggregation, and its eight-pixel shape alignment. The recorded
regions describe submitted rectangles, not the validity of every pixel
inside a sparse GDI drawing operation. There are no application names,
dialog sizes, timers, or color-detection conditions in the fix.

The change is selected by `RDW_INVALIDATE`, used by X11 exposure. Drivers that
request presentation with zero redraw flags retain their previous path.
The surface layout changes, so the GDI driver version is incremented: rebuild
win32u and all enabled drivers together, including the PostScript Unix driver
(`wineps.so`), which also checks this version. Revision 59 packages matching
win32u, winex11 and wineps modules. Fully submitted surfaces avoid region updates;
repeated drawing contained in a simple recorded rectangle avoids allocation.

An adapted reference probe in a disposable Windows 98 SE QEMU image confirmed
that initial exposure and partial first painting preserve untouched screen
contents, while deliberate white fills remain visible. Its 21 applicable
checks passed. Windows 98 does not restore a Wine-style cached window image
after uncovering; those cases wait for application painting. Layered windows
were unavailable and skipped. The archived clean VM was not modified.

Per-pixel alpha, GPU presentation, other display drivers, and mixed-DPI
configurations are outside this probe's coverage.

## Related upstream work

Wine master was inspected at `f62d10f7ac5acc5ec38615f9b5eae47ed2218a5a`
(2026-12-09). It already includes the [black X11 background revert](https://github.com/wine-mirror/wine/commit/73f7ca409a90ee2897655d1debb3a4dba69457e5)
and an [empty clipping-region correction](https://github.com/wine-mirror/wine/commit/c9afae1540f7a0a59600862bacc76e1825455391).
It also [flushes on every surface exposure](https://github.com/wine-mirror/wine/commit/65a3d0cf1c55c92eaa17374f88334e71da854e68).
Its source still initializes surface pixels to white and does not track
previously submitted regions. No equivalent white-exposure fix was found in
that snapshot; a complete master build was not runtime-tested.
