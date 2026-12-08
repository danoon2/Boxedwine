#!/usr/bin/env python3
"""Add independent sky/ground checks to Bang! Bang!'s existing recording.

The original five screenshot gates and all input actions stay byte-for-byte intact.
Native and browser automation consume this same recording from the asset archive.
"""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import struct
import zipfile

PREFIX = 'automation/scripts/bang/play/'
ANCHOR = b'SCREENSHOT=661,450,70,19,screenshot1.bmp'


def solid_bmp(rgb):
    # Two padded 24-bit rows. These 2x2 regions sit inside the client area,
    # away from the title/status bars, cannons and randomized landscape.
    row = bytes(reversed(rgb)) * 2 + b'\0\0'
    return (b'BM' + struct.pack('<IHHI', 70, 0, 0, 54)
            + struct.pack('<IiiHHIIiiII', 40, 2, 2, 1, 24, 0, 16, 0, 0, 0, 0) + row * 2)


def add_checks(source, output, filesystem=None):
    source, output = Path(source), Path(output)
    if output.exists():
        raise ValueError('Choose a new immutable output archive')
    with source.open('rb') as stream:
        source_hash = hashlib.file_digest(stream, 'sha256').hexdigest()
    with zipfile.ZipFile(source) as src:
        script = src.read(PREFIX + 'script.txt')
        if script.count(ANCHOR) != 1 or b'sky.bmp' in script or b'ground.bmp' in script:
            raise ValueError('Unexpected Bang! Bang! recording')
        newline = b'\r\n' if b'\r\n' in script else b'\n'
        new = script.replace(ANCHOR, ANCHOR + newline +
                b'SCREENSHOT=260,65,2,2,sky.bmp' + newline +
                b'SCREENSHOT=260,440,2,2,ground.bmp')
        replacements = {PREFIX + 'script.txt': new}
        if filesystem:
            replacements['automation/filesystem.properties'] = Path(filesystem).read_bytes()
        additions = {PREFIX + 'sky.bmp': solid_bmp((0,255,255)),
                     PREFIX + 'ground.bmp': solid_bmp((0,128,0))}
        if len(src.namelist()) != len(set(src.namelist())) or set(additions) & set(src.namelist()):
            raise ValueError('Duplicate or existing reference member')
        report = dict(source=source.name, source_sha256=source_hash,
                      changed=sorted(replacements), added=sorted(additions),
                      sky=dict(rect=[260,65,2,2],rgb=[0,255,255]),
                      ground=dict(rect=[260,440,2,2],rgb=[0,128,0]),
                      original_five_gates_and_actions_preserved=True,
                      game_files_unchanged=True)
        additions['automation/provenance/bang-color-checks.json'] = (json.dumps(report,indent=2)+'\n').encode()
        with source.open('rb') as raw, zipfile.ZipFile(output,'x') as dst:
            dst.comment = src.comment
            entries = src.infolist()
            for i, info in enumerate(entries):
                copied = copy.copy(info)
                if info.filename in replacements:
                    dst.writestr(copied,replacements[info.filename])
                else:
                    # Copy compressed records verbatim, including original game files.
                    end = entries[i+1].header_offset if i+1 < len(entries) else src.start_dir
                    raw.seek(info.header_offset)
                    copied.header_offset = dst.fp.tell()
                    remaining = end-info.header_offset
                    while remaining:
                        chunk=raw.read(min(remaining,1024*1024))
                        if not chunk: raise EOFError(info.filename)
                        dst.fp.write(chunk);remaining-=len(chunk)
                    dst.filelist.append(copied);dst.NameToInfo[copied.filename]=copied
                    dst.start_dir=dst.fp.tell();dst._didModify=True
            for name, data in additions.items():
                info=zipfile.ZipInfo(name,(2026,12,8,0,0,0));info.compress_type=zipfile.ZIP_DEFLATED;info.external_attr=0o100644<<16
                dst.writestr(info,data)
    with zipfile.ZipFile(output) as dst:
        if dst.testzip() is not None: raise ValueError('Output CRC check failed')
        for name,data in {**replacements,**additions}.items():
            if dst.read(name)!=data: raise ValueError(name)
    with output.open('rb') as stream:
        report.update(size=output.stat().st_size,sha256=hashlib.file_digest(stream,'sha256').hexdigest())
    output.with_suffix(output.suffix+'.json').write_text(json.dumps(report,indent=2)+'\n')
    return report


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path);parser.add_argument('output',type=Path)
    parser.add_argument('--filesystem',type=Path)
    args=parser.parse_args()
    print(json.dumps(add_checks(args.source,args.output,args.filesystem),indent=2))
