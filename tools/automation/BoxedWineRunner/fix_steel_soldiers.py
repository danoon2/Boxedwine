#!/usr/bin/env python3
"""Verify pause and resume before opening Steel Soldiers' mission menu on Metal."""
import argparse
import json
from pathlib import Path
import zipfile

import package_assets

SOURCE_SHA256 = 'ebc5fdcc65582dacf051751c6dc390a0da380d17201e1e0b798cc4eedc020f82'
PLAY = 'automation/scripts/steelsoldiers/profiles/webgl-metal/play/'
REFERENCE = Path(__file__).parent / 'references/steelsoldiers/webgl-metal/paused-state.png'
BASE = b'SCREENSHOT=275,250,91,57,base-3d.png'
PLAYING = b'SCREENSHOT=203,6,35,10,game-ui.png'
PAUSED = b'SCREENSHOT=297,131,36,10,paused-state.png'
TOGGLE = b'KEYDOWN=19\nKEYUP=19'
MENU = b'KEYDOWN=41\nKEYUP=41\nSCREENSHOT=283,276,74,13,mission-menu.png'


def patch_recording(original):
    # The camera can reach the base before the first P takes effect. Check the
    # Pause label separately, then require the HUD to return before Escape.
    old = b'\n'.join((TOGGLE, BASE, TOGGLE, MENU))
    if original.count(old) != 1 or original.count(PLAYING) != 1 or PAUSED in original:
        raise ValueError('Unexpected or already updated Steel Soldiers Metal recording')
    new = b'\n'.join((TOGGLE, BASE, PAUSED, b'PRESSDURATION=2000', TOGGLE,
                      b'PRESSDURATION=500', PLAYING, MENU))
    return original.replace(old, new)


def package(source, output, runner, qualification):
    if package_assets.sha256(source) != SOURCE_SHA256:
        raise ValueError('Source must be the pinned automation100 archive')
    with zipfile.ZipFile(source) as archive:
        recording = patch_recording(archive.read(PLAY + 'script.txt'))
    return package_assets.package(
        source, output, runner, recordings={PLAY + 'script.txt': recording},
        references={PLAY + 'paused-state.png': REFERENCE.read_bytes()},
        qualification=qualification)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--runner', type=Path, required=True)
    parser.add_argument('--qualification', type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(package(args.source, args.output, args.runner,
                             json.loads(args.qualification.read_text())), indent=2))
