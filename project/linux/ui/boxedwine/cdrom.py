# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Ordered host disc images, stored using the shared library metadata format."""
import os
from pathlib import Path, PureWindowsPath
import re
from .files import Work, beneath, no_links, validate_relative, within


def is_image(path):
    return Path(path).suffix.lower() in ('.iso', '.cue')


def prepare_images(paths, work=None):
    """Check user-selected media without copying it or changing the source files."""
    work = work or Work()
    if isinstance(paths, (str, Path)):
        paths = [paths]
    images = list(dict.fromkeys(os.path.abspath(path) for path in paths))
    if not images:
        raise ValueError('Choose an ISO or CUE disc image.')
    validate_images(images)
    for path in images:
        work.check()
        image = no_links(path)
        if not is_image(image) or not image.is_file() or not os.access(image, os.R_OK):
            raise ValueError('Choose a readable ISO or CUE disc image: ' + path)
        if image.suffix.lower() == '.cue':
            check_tracks(image, work)
    return images


def check_tracks(cue, work):
    with cue.open('rb') as stream:
        data = stream.read(1024 * 1024 + 1)
    if len(data) > 1024 * 1024:
        raise ValueError('The CUE sheet is larger than 1 MB: ' + str(cue))
    found = False
    for line in data.splitlines():
        if not re.match(rb'^\s*FILE(?:\s|$)', line, re.I):
            continue
        work.check()
        entry = re.fullmatch(rb'\s*FILE\s+(?:"([^"]+)"|(\S+))\s+(?:BINARY|MOTOROLA|WAVE)\s*', line, re.I)
        if not entry or b'\0' in line:
            raise ValueError('Invalid or unsupported FILE entry in CUE sheet: ' + str(cue))
        name = os.fsdecode(entry[1] or entry[2]).replace('\\', '/')
        track = no_links(cue.parent / name)
        if not within(track, cue.parent) or not track.is_file() or not os.access(track, os.R_OK):
            raise ValueError('Keep this track file in the CUE sheet’s folder or a subfolder:\n' + name)
        found = True
    if not found:
        raise ValueError('The CUE sheet contains no track files: ' + str(cue))


def archive_paths(value):
    paths = (value or '').replace('\r\n', '\n').split('\n')
    if not 1 <= len(paths) <= 256 or len({p.casefold() for p in paths}) != len(paths):
        raise ValueError('CDROMImages needs 1–256 distinct ISO paths, one per line.')
    for path in paths:
        validate_relative(path)
        if (len(path.encode('utf-8')) > 4096 or ':' in path or
                any(127 <= ord(c) <= 159 for c in path) or not path.lower().endswith('.iso')):
            raise ValueError('CDROMImages must name ISO files inside the ZIP.')
    return paths


def has_installer(app):
    return bool(app.get('installer') or app.get('installFromDisc'))


def validate_images(paths):
    if (not isinstance(paths, list) or len(paths) > 256 or
            any(not isinstance(path, str) or not path.strip() or len(path) > 8192 or
                any(c in path for c in '\0\r\n') or
                not (Path(path).is_absolute() or PureWindowsPath(path).is_absolute() or path.startswith('Discs/')) for path in paths)):
        raise ValueError('Choose up to 256 CD-ROM images using full paths or app-owned Discs/ paths.')
    for path in paths:
        if path.startswith('Discs/'):
            archive_paths(path)
    # Retain unavailable files (including paths imported from another host) so
    # the user can open settings and replace them before launching.


def launch_options(paths, root, installing=False):
    validate_images(paths)
    paths = [str(beneath(root.parent, path)) if path.startswith('Discs/') else path for path in paths]
    if not paths:
        return []
    for path in paths:
        if not Path(path).is_absolute() or not Path(path).is_file():
            raise ValueError('CD-ROM image is unavailable: ' + path +
                             '\nChoose or remove it in App Settings → General.')
    if installing:
        # The user may have moved track files or replaced discs since setup.
        prepare_images(paths)
    devices = root / 'home/username/.wine/dosdevices'
    for letter in 'efghijklmnopqrstuvwxyz':
        # Include native symlinks (even dangling ones) and Boxedwine .link files.
        names = [letter + suffix for suffix in (':', '::', '(_colon_)', '(_colon_)(_colon_)')]
        if any((devices / name).exists() or (devices / name).is_symlink()
               for name in names + [name + '.link' for name in names]):
            continue
        return [value for path in paths for value in ('-cdrom', path, letter)]
    raise ValueError('No free CD-ROM drive letter is available from E: to Z:.')
