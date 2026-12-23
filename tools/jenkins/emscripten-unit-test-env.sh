#!/bin/bash
# Source from the workspace root, including workspaces restored from a test stash.
source tools/jenkins/emscripten-env.sh || return 1
case "$(uname -s)" in
    Darwin) export BOXEDWINE_FIREFOX="${BOXEDWINE_FIREFOX:-/Applications/Firefox.app/Contents/MacOS/firefox}" ;;
    *) export BOXEDWINE_FIREFOX="${BOXEDWINE_FIREFOX:-/usr/bin/firefox}" ;;
esac
if [[ ! -x "$BOXEDWINE_FIREFOX" ]]; then
    echo "Firefox not found at $BOXEDWINE_FIREFOX" >&2
    return 1
fi
