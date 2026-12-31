#!/bin/bash
# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

jobs="$1"
id=org.boxedwine.Boxedwine

# The CD-ROM status bar invokes zenity when switching discs at runtime.
mkdir zenity
tar -xf zenity.tar.xz -C zenity --strip-components=1
meson setup zenity-build zenity --prefix=/app --buildtype=release -Dmanpage=false
ninja -C zenity-build -j "$jobs" src/zenity
install -Ds zenity-build/src/zenity /app/bin/zenity
install -Dm644 zenity/COPYING /app/share/licenses/zenity/COPYING

cd project/linux
# GLEW includes the optional GLU headers by default. The emulator only uses GL.
make native-ui JOBS="$jobs" SDL3_ARCHIVE="$PWD/../../sdl3.tar.gz" GCC_EXTRA_FLAGS=-DGLEW_NO_GLU
mkdir -p /app/lib/boxedwine
cp -a Build/NativeUI/{boxedwine-ui,Runtime,ui} /app/lib/boxedwine/
strip --strip-unneeded /app/lib/boxedwine/Runtime/boxedwine-engine
ln -s ../lib/boxedwine/boxedwine-ui /app/bin/boxedwine-ui
install -Dm644 "ui/$id.desktop" "/app/share/applications/$id.desktop"
install -Dm644 "Build/NativeUI/ui/resources/$id.png" "/app/share/icons/hicolor/256x256/apps/$id.png"
install -Dm644 "packaging/$id.metainfo.xml" "/app/share/metainfo/$id.metainfo.xml"
python3 -c 'from pathlib import Path; from package_deb import write_licenses; write_licenses(Path("/app/share/licenses/boxedwine"))'
