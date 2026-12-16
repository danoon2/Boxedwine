#!/usr/bin/env python3
"""Build automation99 with Diablo II checks that accept either dialog order.

Requires Pillow. All game files and recording inputs are preserved.
"""
import argparse
import copy
import hashlib
import io
import json
from pathlib import Path
import zipfile
from PIL import Image

PREFIX = 'automation/scripts/diablo2/'
SOURCE_SHA256 = 'e64a3f680e8cb49334a3eefda02b23ceaa1b976ab8324cc6b22e3e02e1d66edc'
RECORDINGS = [PREFIX + 'install/script.txt'] + [
    PREFIX + f'profiles/native-{profile}/install/script.txt'
    for profile in ('adreno', 'asahi', 'intel', 'nvidia')]
GATE = b'SCREENSHOT=173,179,453,241,video-test.png'
VISIBLE_GATE = b'SCREENSHOT=184,213,427,37,video-test.png'
REFERENCES = [name.replace('script.txt', 'video-test.png') for name in RECORDINGS]


def patch_recording(original):
    if (original.count(GATE) != 1 or VISIBLE_GATE in original or
            sum(line.startswith(b'SCREENSHOT=') for line in original.splitlines()) != 8):
        raise ValueError('Unexpected or already updated Diablo II recording')
    # The identifying instructions remain above the readme's rectangle. The
    # existing Run Test click is below it; no new input or timing is needed.
    return original.replace(GATE, VISIBLE_GATE)


def crop_reference(original):
    image = Image.open(io.BytesIO(original))
    if image.size != (453, 241):
        raise ValueError(f'Unexpected video-test reference dimensions: {image.size}')
    output = io.BytesIO()
    image.crop((11, 34, 438, 71)).save(output, format='PNG')
    return output.getvalue()


def sha256(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def package(source, output, qualification):
    source, output = Path(source), Path(output)
    if output.exists():
        raise ValueError('Choose a new immutable output archive')
    source_hash = sha256(source)
    if source_hash != SOURCE_SHA256:
        raise ValueError('Source must be the pinned automation98 archive')
    report = dict(release=99, source=source.name, source_sha256=source_hash,
                  changed=RECORDINGS + REFERENCES + ['automation/validation.json'],
                  video_test_region=dict(original=[173,179,453,241], updated=[184,213,427,37]),
                  all_eight_screenshot_gates_and_all_input_actions_preserved=True,
                  game_files_and_other_reference_images_unchanged=True,
                  qualification=qualification)
    provenance = 'automation/provenance/diablo2-dialog-order.json'
    old_validation = f'automation/provenance/{source.stem}-validation.json'
    with zipfile.ZipFile(source) as src:
        names = src.namelist()
        if len(names) != len(set(names)) or provenance in names or old_validation in names:
            raise ValueError('Duplicate members or existing dialog-order provenance')
        prior_validation = src.read('automation/validation.json')
        report['filesystem'] = json.loads(prior_validation)['filesystem']
        actual = {n for n in names if n.startswith(PREFIX) and n.endswith('/install/script.txt')}
        if actual != set(RECORDINGS):
            raise ValueError(f'Unexpected Diablo II installer profiles: {sorted(actual)}')
        replacements = {name: patch_recording(src.read(name)) for name in RECORDINGS}
        replacements.update({name: crop_reference(src.read(name)) for name in REFERENCES})
        payload = (json.dumps(report, indent=2) + '\n').encode()
        replacements['automation/validation.json'] = payload
        entries = src.infolist()
        with source.open('rb') as raw, zipfile.ZipFile(output, 'x') as dst:
            dst.comment = src.comment
            for i, info in enumerate(entries):
                copied = copy.copy(info)
                if info.filename in replacements:
                    dst.writestr(copied, replacements[info.filename])
                else:
                    # Preserve every other compressed record byte-for-byte.
                    end = entries[i + 1].header_offset if i + 1 < len(entries) else src.start_dir
                    raw.seek(info.header_offset)
                    copied.header_offset = dst.fp.tell()
                    remaining = end - info.header_offset
                    while remaining:
                        chunk = raw.read(min(remaining, 1024 * 1024))
                        if not chunk:
                            raise EOFError(info.filename)
                        dst.fp.write(chunk)
                        remaining -= len(chunk)
                    dst.filelist.append(copied)
                    dst.NameToInfo[copied.filename] = copied
                    dst.start_dir = dst.fp.tell()
                    dst._didModify = True
            dst.writestr(provenance, payload, compress_type=zipfile.ZIP_DEFLATED)
            dst.writestr(old_validation, prior_validation, compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(source) as src, zipfile.ZipFile(output) as dst:
        if dst.testzip() is not None:
            raise ValueError('Output CRC check failed')
        if set(dst.namelist()) != set(src.namelist()) | {provenance, old_validation}:
            raise ValueError('Unexpected archive members')
        if dst.read(old_validation) != prior_validation:
            raise ValueError('Prior validation was not preserved')
        for name, content in replacements.items():
            if dst.read(name) != content:
                raise ValueError(f'Incorrect recording: {name}')
        for name in set(src.namelist()) - set(replacements):
            if (src.getinfo(name).CRC, src.getinfo(name).file_size) != (
                    dst.getinfo(name).CRC, dst.getinfo(name).file_size):
                raise ValueError(f'Unrelated member changed: {name}')
    report.update(size=output.stat().st_size, sha256=sha256(output),
                  crc_verified=True, preserved_content_verified=True)
    output.with_suffix(output.suffix + '.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--qualification', required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(package(args.source, args.output,
                             json.loads(args.qualification.read_text())), indent=2))
