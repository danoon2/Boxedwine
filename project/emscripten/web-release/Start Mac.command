#!/bin/sh
set -eu
# A terminal running through Rosetta reports x86_64 even on Apple silicon.
if [ "$(uname -m)" != arm64 ] && [ "$(sysctl -n sysctl.proc_translated 2>/dev/null || true)" != 1 ]; then
    echo "The Boxedwine Web launcher requires a Mac with Apple silicon." >&2
    exit 1
fi
exec "$(dirname "$0")/launchers/darwin-arm64" "$@"
