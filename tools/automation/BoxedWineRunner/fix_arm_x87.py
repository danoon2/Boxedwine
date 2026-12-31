#!/usr/bin/env python3
"""Build automation105 using the x86 reference for 3DMark2001 scene 2 on ARM64."""
import argparse
import json
from pathlib import Path
import zipfile

import package_assets

SOURCE_SHA256 = 'ec4e7c7b6682206aef8e9a5b99a72c9c02b2ea5cdf4302887192d56913574ec2'
PROFILES = 'automation/scripts/3dmark2001/profiles/'
ARM_PROFILES = ('native-metal', 'native-adreno', 'native-asahi')


def package(source, output, runner, qualification):
    if package_assets.sha256(source) != SOURCE_SHA256:
        raise ValueError('Source must be the pinned automation104 archive')
    checkpoint = b'SCREENSHOT=450,450,240,160,quality2.png\n'
    updated = checkpoint.replace(b'quality2.png', b'quality2-x87.png')
    recordings, references = {}, {}
    with zipfile.ZipFile(source) as archive:
        image = archive.read(PROFILES + 'native-nvidia/play/quality2.png')
        for profile in ARM_PROFILES:
            play = PROFILES + profile + '/play/'
            script = archive.read(play + 'script.txt')
            if script.count(checkpoint) != 1:
                raise ValueError(f'Expected one quality2 checkpoint for {profile}')
            recordings[play + 'script.txt'] = script.replace(checkpoint, updated)
            references[play + 'quality2-x87.png'] = image
    return package_assets.package(source, output, runner, recordings=recordings, references=references,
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
