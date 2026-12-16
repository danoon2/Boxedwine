#!/usr/bin/env python3
"""Build automation100 with MechCommander 2 Load recovery on every native profile."""
import argparse
import json
from pathlib import Path
import zipfile

SOURCE_SHA256 = 'bc7948461304672a2d293680745b3e51ab8d782a9bb09b59c0c7da3601bd6187'
PREFIX = 'automation/scripts/mechcommander2/'
RECORDINGS = [PREFIX + 'play/script.txt'] + [
    PREFIX + f'profiles/native-{profile}/play/script.txt'
    for profile in ('asahi', 'intel', 'metal', 'nvidia')]
ADRENO = PREFIX + 'profiles/native-adreno/play/script.txt'
HUD = b'SCREENSHOT=144,390,145,9,mission-hud.png'
RETRY = b'WHILEWAITING=5,LBUTTON,552,438'
RESET = b'WHILEWAITING=0'
RECOVERY = b'\n'.join((RETRY, HUD, RESET))


def patch_recording(original):
    # The initial click and five-second wait stay intact. Disable Load recovery
    # before selecting a unit so it cannot click into the running mission.
    if (original.count(HUD) != 1 or RETRY in original or
            b'MOUSEUP=0,552,438\nWAIT=5\n' + HUD + b'\nMOVETO=164,416\n' not in original):
        raise ValueError('Unexpected or already updated MechCommander 2 recording')
    return original.replace(HUD, RECOVERY)


def replacements(archive):
    actual = {name for name in archive.namelist()
              if name.startswith(PREFIX) and name.endswith('/play/script.txt')}
    if actual != set(RECORDINGS) | {ADRENO}:
        raise ValueError(f'Unexpected MechCommander 2 profiles: {sorted(actual)}')
    if archive.read(ADRENO).count(RECOVERY) != 1:
        raise ValueError('Expected the original Adreno Load recovery')
    return {name: patch_recording(archive.read(name)) for name in RECORDINGS}


def package(source, output, runner, qualification):
    import package_assets

    if package_assets.sha256(source) != SOURCE_SHA256:
        raise ValueError('Source must be the pinned automation99 archive')
    with zipfile.ZipFile(source) as archive:
        scripts = replacements(archive)
    return package_assets.package(source, output, runner, recordings=scripts,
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
