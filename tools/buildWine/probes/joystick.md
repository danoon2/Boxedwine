# Wine 11 joystick and gamepad probe

Boxedwine opens controllers with SDL3 on desktop and in the browser.
The Wine 11 patch reads
`/dev/input/boxedwine-v1` and builds HID devices with Wine's report helpers.
It reuses the SDL Unix call slots, so leave **Enable SDL** checked in
`joy.cpl`. Older engines without the node fall back to Wine's SDL backend.
The direct path requires no guest SDL library.

Each open receives connected devices followed by changes. The 96-byte
little-endian format is in `include/devjoystick.h`. Four slots are available.
The instance changes when a device is replaced. Zero means disconnected.
When a slot opens, Boxedwine checks for controllers that connected while
all four slots were occupied. Other controllers keep their slot numbers.
Mapped gamepads use Wine's gamepad layout with signed sticks, positive
triggers, a D-pad and XInput support. Other devices expose up to eight
axes (X, Y, Z, Rx, Ry, Rz, slider, dial), four hats and 32 buttons.
The bridge is input-only. Rumble and force feedback are unsupported.

## Build and run

Use the normal Wine 11 build recipe or apply
`wine11_boxedwine_joystick.patch` and `wine11_joystick_panel.patch` from
`tools/buildWine/patches` in a clean Wine 11 source tree before configuring
a 32-bit build. For an existing filesystem, build the targets with
`make dlls/winebus.sys/winebus.so dlls/joy.cpl/joy.cpl.so dlls/windows.gaming.input/all`.
Supply an overlay before the original Wine 11 ZIP with these entries.

* Put `winebus.so`, `joy.cpl.so` and `windows.gaming.input.dll.so` in
  `opt/wine/lib/wine/i386-unix/`.
* Put the rebuilt `windows.gaming.input.dll` PE stub in both
  `opt/wine/lib/wine/i386-windows/` and
  `home/username/.wine/drive_c/windows/system32/`. Its export name must
  include the final `.dll` for Wine to find the Unix module.

Build the Windows probes from the repository root with MinGW.

```sh
mkdir -p tmp/joystick/bin
for v in 7 8; do
    lib=dinput
    if [ "$v" = 8 ]; then lib=dinput8; fi
    i686-w64-mingw32-gcc -O2 -Wall -DDIRECTINPUT_VERSION=0x0${v}00 \
        tools/buildWine/probes/joystick.c -o tmp/joystick/bin/joy$v.exe \
        -l$lib -ldxguid -lwinmm -lxinput -mwindows
done
i686-w64-mingw32-gcc -O2 -Wall -mwindows tools/buildWine/probes/joystick-panel.c \
    -o tmp/joystick/bin/panel.exe -lcomctl32
```

Run the script with a native recorder-enabled command-line engine, the
Wine 11 filesystem, and the overlay. Omit the overlay for a filesystem
that already contains the patch.

```sh
python3 tools/buildWine/probes/joystick.py /path/to/boxedwine \
    /path/to/TinyCore15Wine11.0.zip tmp/joystick/bin --overlay tmp/joystick/joy.zip
```

The host environment variable `BOXEDWINE_TEST_JOYSTICK=stick` or `pad`
isolates a virtual SDL device in recorder builds. The stick alternates X,
button 1 and the POV hat. Both DirectInput versions and WinMM must report
both positions. The pad test checks XInput left stick, A, D-pad right
and full trigger travel. Pass `--inspect` to use a real controller instead.
This only checks enumeration and reading through DirectInput and WinMM.
XInput status is informational because ordinary flight sticks need not
support XInput. For interactive testing run `/bin/wine control.exe joy.cpl`
with the same ZIP order and without the test variable.

Add `--panel` to cycle through all four tabs of the real Wine property sheet
twice and close it. Combine it with `--inspect` for an attached controller.
On the first tab, a mapped pad belongs in **Connected (XInput devices)**,
while an ordinary stick belongs in **Connected (DirectInput devices)**.
Both should be selectable on the DInput and Windows.Gaming.Input tabs.

## Browser builds

Use a current Emscripten build and Wine 11 filesystem revision 75 or later.
Open the player on HTTPS or localhost, focus it and press a controller button
before launching a game that only checks for controllers at startup.
The browser decides which devices it exposes. SDL3 converts the standard
Gamepad API layout to a gamepad with a D-pad hat and analog triggers.
Nonstandard devices keep the axes and buttons exposed by the browser.

SDL 3.4.2 caches the initial browser readings and sends only changes. The
wrapper in `source/sdl/emscripten/joystick.cpp` gives the open-time poll a
neutral baseline, initializes the axes with SDL's internal
`SDL_SendJoystickAxis`, then polls the live controls before the first
winebus report. This also centers the right stick on XInput controllers.
In multithreaded builds the other wrappers proxy three device ID queries
from the SDL worker to the browser thread. Recheck these workarounds when
upgrading SDL.

Build the three probes above, then run the following from the repository
root with Python Playwright and Chromium installed. Use `--channel chrome`
to run the installed Chrome browser instead.

```sh
for mode in Release MultiThreaded Jit MultiThreadedJit; do
    python3 tools/buildWine/probes/joystick_web.py \
        "project/emscripten/Build/$mode" /path/to/TinyCore15Wine11.0-web.zip \
        tmp/joystick/bin || exit 1
done
```

The test serves an isolated copy of each build on loopback. It first reads
the guest device with five simulated controllers to check the centered
right stick, held controls, first movement, releases and slot replacement.
It then simulates a joystick connected after startup for DirectInput 7, DirectInput 8 and
WinMM, then starts with a standard gamepad attached for XInput and two
passes through the four Game Controllers tabs. It replaces only the
page's Gamepad API input. Physical controller visibility still needs a
manual check with the target browser and device.
