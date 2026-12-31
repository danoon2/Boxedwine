#!/bin/bash
# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

# Some Linux builders have neither SDL3 nor CMake. Keep the build tool
# private to this checkout so the release branches keep their existing SDKs.
version=3.31.8
arch=$(uname -m)
case "$arch" in
    x86_64)  sha=630615d8e98ac33eba7fbe472626dff5c899c85af3c024585ae109166a6909d0 ;;
    aarch64) sha=609735983e3bdf24b6ab379d918458d64196fe72b98226f62dd5e9fe7b2997cc ;;
    *) echo "Install CMake 3.24 or newer to build SDL3 on $arch" >&2; exit 1 ;;
esac

name=cmake-$version-linux-$arch
mkdir -p "$1"
cd "$1"
if [[ ! -x "$name/bin/cmake" ]]; then
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    curl -fsSL --retry 3 "https://github.com/Kitware/CMake/releases/download/v$version/$name.tar.gz" -o "$tmp/cmake.tar.gz"
    echo "$sha  $tmp/cmake.tar.gz" | sha256sum -c - >&2
    tar -xzf "$tmp/cmake.tar.gz" -C "$tmp"
    mv "$tmp/$name" .
fi
echo "$PWD/$name/bin/cmake"
