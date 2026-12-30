#!/bin/sh
set -eu
case "$(uname -m)" in
    x86_64) arch=amd64 ;;
    aarch64|arm64) arch=arm64 ;;
    *) echo "Boxedwine Web supports x86-64 and ARM64 Linux." >&2; exit 1 ;;
esac
exec "$(dirname "$0")/launchers/linux-$arch" "$@"
