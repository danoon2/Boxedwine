#!/usr/bin/env python3
# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the UI and Wine smoke tests against the installed Flatpak on a desktop."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

APP = 'org.boxedwine.Boxedwine'
TESTS = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--wine', type=Path, required=True, help='Pinned full Wine filesystem ZIP')
    parser.add_argument('--catalog', type=Path, help='Pinned demo catalog ZIP')
    args = parser.parse_args()
    subprocess.run(['flatpak', 'run', APP, '--help'], check=True, timeout=30)
    # Put only fixtures and test drivers in the sandbox. Import the shipped UI
    # and run its engine without granting any filesystem or device overrides.
    cache = Path.home() / '.var/app' / APP / 'cache'
    with tempfile.TemporaryDirectory(prefix='flatpak-smoke-', dir=cache) as temp:
        root = Path(temp)
        for script in ('test_core.py', 'gui_smoke.py', 'runtime_smoke.py'):
            shutil.copyfile(TESTS / script, root / script)
        runner = ['flatpak', 'run', '--command=python3',
                  '--env=PYTHONPATH=/app/lib/boxedwine/ui', f'--env=XDG_DATA_HOME={root}/data', APP]
        gui = [root / 'gui_smoke.py', '--output', root / 'screens']
        if args.catalog:
            shutil.copyfile(args.catalog, root / 'catalog.zip')
            gui.extend(['--catalog', root / 'catalog.zip'])
        subprocess.run(runner + gui, check=True, timeout=90)
        shutil.copyfile(args.wine, root / 'wine.zip')
        subprocess.run(runner + [root / 'runtime_smoke.py',
                                 '--engine', '/app/lib/boxedwine/Runtime/boxedwine-engine',
                                 '--wine', root / 'wine.zip'], check=True, timeout=360)


if __name__ == '__main__':
    main()
