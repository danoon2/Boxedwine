#!/usr/bin/env python3
# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build a native, single-file Boxedwine Flatpak without installing it."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import urllib.request

from build_deb_container import source_archive

LINUX = Path(__file__).resolve().parent
APP = 'org.boxedwine.Boxedwine'
GNOME = '50'
ARCHES = {'x86_64': 'x64', 'aarch64': 'arm64'}
ZENITY = 'https://download.gnome.org/sources/zenity/4.2/zenity-4.2.2.tar.xz'
ZENITY_SHA256 = '019186a996096ef4fc356e21577b5673f5baa3a29ac8e3d608b753371c18018d'
FLATHUB = 'https://dl.flathub.org/repo/flathub.flatpakrepo'


def build(jobs):
    arch = subprocess.check_output(['flatpak', '--default-arch'], text=True).strip()
    if arch not in ARCHES:
        raise ValueError('Build on an x86_64 or aarch64 Linux machine')
    if jobs < 1:
        raise ValueError('The job count must be positive')
    output = LINUX / 'Build/Deploy/Linux' / ARCHES[arch]
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='flatpak-', dir=LINUX / 'Build') as temporary:
        work = Path(temporary)
        stage = work / 'app'
        repo = work / 'repo'
        subprocess.run(['flatpak', 'build-init', stage, APP, 'org.gnome.Sdk',
                        'org.gnome.Platform', GNOME], check=True)
        # Compile only the Linux build inputs, with no host objects or network
        # access in the SDK. The disc picker cannot use a host installation.
        inputs = work / 'inputs'
        inputs.mkdir()
        source_archive(inputs / 'source.tar')
        # The sandbox has no network access. Stage the pinned SDL source
        # for SDKs that do not ship SDL3 development files.
        source = json.loads((LINUX.parents[1] / 'resources/sdl3.lock.json').read_text())['source']
        with urllib.request.urlopen(source['url'], timeout=90) as response:
            archive = response.read()
        if hashlib.sha256(archive).hexdigest() != source['sha256']:
            raise ValueError('SDL source checksum mismatch')
        (inputs / 'sdl3.tar.gz').write_bytes(archive)
        with urllib.request.urlopen(ZENITY, timeout=90) as response:
            archive = response.read()
        if hashlib.sha256(archive).hexdigest() != ZENITY_SHA256:
            raise ValueError('Zenity source checksum mismatch')
        (inputs / 'zenity.tar.xz').write_bytes(archive)
        subprocess.run(['flatpak', 'build', '--unshare=network', '--nofilesystem=host',
                        '--nofilesystem=home', '--bind-mount=/run/build/boxedwine=' + str(inputs),
                        '--build-dir=/run/build/boxedwine', stage, 'bash', '-ec',
                        'tar -xf source.tar && exec bash project/linux/packaging/build-in-flatpak.sh "$1"',
                        'boxedwine-build', str(jobs)], check=True)
        subprocess.run(['flatpak', 'build-finish', '--command=boxedwine-ui',
                        '--share=network', '--share=ipc', '--device=dri',
                        '--socket=wayland', '--socket=fallback-x11', '--socket=pulseaudio',
                        stage], check=True)
        subprocess.run(['flatpak', 'build-export', repo, stage, 'stable'], check=True)
        bundle = work / f'Boxedwine-linux-{ARCHES[arch]}.flatpak'
        subprocess.run(['flatpak', 'build-bundle', '--runtime-repo=' + FLATHUB,
                        repo, bundle, APP, 'stable'], check=True)
        return bundle.replace(output / bundle.name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs', type=int, default=6)
    print('Built', build(parser.parse_args().jobs))
