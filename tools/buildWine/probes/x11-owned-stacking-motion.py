#!/usr/bin/env python3
"""Replay an owner mouse move queued before the owned popup was mapped.

Run alongside owned.exe on its private Xvfb display. See x11-owned-stacking.md.
"""

from pathlib import Path
import sys
import time

from Xlib import X, display, protocol


def replay(log):
    x = display.Display()
    root = x.screen().root
    deadline = time.monotonic() + 60
    while not log.exists() or 'show owner after popup order=' not in log.read_text():
        if time.monotonic() >= deadline:
            sys.exit('Timed out waiting for owned.exe to show A and B')
        time.sleep(0.01)

    # A is the only 320x240 window on the probe desktop. The next check pumps
    # messages while B covers (160,160), a point 96 pixels inside A's origin.
    visible = {}
    for window in root.query_tree().children:
        if window.get_attributes().map_state == X.IsViewable:
            g = window.get_geometry()
            visible[g.x, g.y, g.width, g.height] = window
    owner = visible[64, 64, 320, 240]
    popup = visible[96, 96, 240, 160]
    owner.send_event(protocol.event.MotionNotify(
        time=X.CurrentTime, root=root, window=owner, child=X.NONE, detail=X.NotifyNormal,
        root_x=160, root_y=160, event_x=96, event_y=96, state=0, same_screen=True,
    ), event_mask=X.PointerMotionMask)
    x.sync()
    if 'focus owner order=' in log.read_text():
        sys.exit('Missed the focus check. Repeat on an idle display with a fresh log.')
    print(f'Sent stale motion to owner {owner.id:#x} under popup {popup.id:#x}')


if __name__ == '__main__':
    replay(Path(sys.argv[1]))
