#!/usr/bin/env python3
"""Build automation104 with the Tropico copy timeout and Asahi WebGL profile."""
import argparse
import json
from pathlib import Path
import zipfile

import package_assets

SOURCE_SHA256 = '6dada8f5b2c9ada23e55d0bc351cc20b0eb6f0f449d6e0c0a37f153047025cbf'
TROPICO = 'automation/scripts/tropico/install/script.txt'
WEBGL = 'automation/scripts/3dmark2001/profiles/webgl/'
ASAHI = 'automation/scripts/3dmark2001/profiles/webgl-asahi/'
REFERENCES = Path(__file__).parent / 'references/3dmark2001/webgl-asahi'


def extend_copy_timeout(script):
    # TIMEOUT persists across commands. Restore the five-minute default as
    # soon as setup finishes copying the files.
    completed = b'SCREENSHOT=324,149,311,61,completed.png\r\n'
    if script.count(completed) != 1 or b'TIMEOUT=' in script:
        raise ValueError('Unexpected or already updated Tropico install recording')
    return script.replace(completed, b'TIMEOUT=600\r\n' + completed + b'TIMEOUT=300\r\n')


def package(source, output, runner, qualification):
    if package_assets.sha256(source) != SOURCE_SHA256:
        raise ValueError('Source must be the pinned automation103 archive')
    with zipfile.ZipFile(source) as archive:
        install = extend_copy_timeout(archive.read(TROPICO))
    images = {ASAHI + f'play/quality{i}.png': (REFERENCES / f'quality{i}.png').read_bytes()
              for i in range(1, 5)}
    return package_assets.package(source, output, runner, recordings={TROPICO: install},
                                  profile_copies={WEBGL: ASAHI}, references=images,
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
