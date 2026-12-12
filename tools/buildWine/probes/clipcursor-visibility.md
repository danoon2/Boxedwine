# Cursor visibility during mouse capture

The Wine 11 input helper owns a separate input queue. Reading `set_cursor`
from that queue gives a null cursor, so starting or resizing a mouse grab
can hide the foreground application's unchanged cursor. RollerCoaster Tycoon
Demo reproduces this in its menu and park. Repeating `SetCursor` with the
same handle does not repair the native cursor.

`wine11_x11_input_thread.patch` queries `NtUserGetCursorInfo` for the
foreground cursor and its visibility instead. It retains deliberate hiding
through `ShowCursor(FALSE)` and `SetCursor(NULL)`.

## Run

Use Linux or WSL with Python 3, Xvfb, libX11, libXtst, libXfixes, and
`i686-w64-mingw32-gcc`. Supply a native Wine build with the input-helper patch
and its matching wineserver. Keep artifacts on the Linux filesystem.

```sh
python3 tools/buildWine/probes/clipcursor-visibility.py \
  --wine /path/to/wine-build/wine \
  --wineserver /path/to/wine-build/server/wineserver \
  --output /tmp/clipcursor-visibility-results
```

The runner creates its own Wine prefix and private Xvfb on `:196`; use
`--display` to select another unused display. XFixes reads the displayed
cursor pixels, rather than relying on Wine's own cursor state. The test
records arrow/cross references and checks initial capture, resized clipping,
shape changes, both hiding mechanisms, hidden reacquisition, restoration,
and release. Results and logs remain in the output directory.

On 2026-12-12, the native input-helper baseline failed `clipped_arrow` and
`resized_arrow` with fully transparent cursor pixels. The patched build
passed all 12 checks. The focused DirectInput 7 matrix also passed its four
pumping/blocked-thread and acquisition lifecycle cases. In Windows Boxedwine,
the filesystem 59 driver reproduced the missing cursor in RollerCoaster
Tycoon Demo; the rebuilt driver restored it in the menu and Forest Frontiers.
This validation does not cover browser builds or sustained play.
