# Foreground window composition

This probe creates overlapping, unowned top-level windows. After checking the
green foreground window, it repaints only the red background window blue. The
browser recording requires both the changed background and the unchanged green
foreground, then closes the guest normally. It checks the displayed composite;
reading a window's own GDI pixels would miss a compositor ordering defect.

Build the 32-bit probe using MinGW:

```sh
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Wno-unused-parameter \
  tools/buildWine/probes/popup-composition.c -o /tmp/popup-composition.exe \
  -luser32 -lgdi32
```

Run against each multithreaded browser build, with a full Wine filesystem and
a new output directory each time:

```sh
python3 tools/buildWine/probes/popup-composition.py \
  --build project/emscripten/Build/AutomationMultiThreaded \
  --filesystem /path/to/TinyCore15Wine11.0.zip \
  --exe /tmp/popup-composition.exe --output /tmp/popup-composition-mt
```

Use `AutomationMultiThreadedJit` for MTJIT. The runner records input hashes,
phase logs, checkpoints, and failures, and never retries. Startup has a separate
120-second allowance; the actual repaint check has 20 seconds.

With the old dirty-window second pass in `XServer::draw`, a background repaint
was drawn again after the clean foreground. The initial green and changed blue
checks passed, but the final green check failed with blue pixels. Compositing
all mapped windows once in stacking order preserves the foreground. Force
Commander's installer independently exposed the same defect: its focused
README dialog disappeared behind the setup background without being unmapped.
