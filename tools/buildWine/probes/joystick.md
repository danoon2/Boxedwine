# Wine 11 joystick and gamepad probe

Native Boxedwine opens controllers with host SDL3. The Wine 11 patch reads
`/dev/input/boxedwine-v1` and builds HID devices with Wine's report helpers.
It reuses the SDL Unix call slots, so leave **Enable SDL** checked in
`joy.cpl`. Older engines without the node fall back to Wine's SDL backend.
The direct path requires no guest SDL library.

Each open receives connected devices followed by changes. The 96-byte
little-endian format is in `include/devjoystick.h`. Four slots are available.
The instance changes when a device is replaced. Zero means disconnected.
Mapped gamepads use Wine's gamepad layout with signed sticks, positive
triggers, a D-pad and XInput support. Other devices expose up to eight
axes (X, Y, Z, Rx, Ry, Rz, slider, dial), four hats and 32 buttons.
The current bridge is input-only. Rumble, force feedback and browser input
are outside this implementation.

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
