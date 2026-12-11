# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Public version shared with the emulator, including relocatable UI packages."""
from pathlib import Path
import re


def from_header(path):
    header = path.read_text()
    release = re.search(r'^#define BOXEDWINE_VERSION_STR "([^"]+)"', header, re.MULTILINE)[1]
    version = re.search(r'^#define BOXEDWINE_VERSION_DISPLAY "([^"]+)"', header, re.MULTILINE)[1]
    return f'{release} ({version})'


def application_version(resources):
    bundled = resources / 'version.txt'
    if bundled.is_file():
        return bundled.read_text().strip()
    return from_header(Path(__file__).resolve().parents[4] / 'include/boxedwine.h')
