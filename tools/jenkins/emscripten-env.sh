#!/bin/bash
# Source from a checkout or a unit-test stash. Keep the legacy SDK untouched.
boxedwine_tools="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)" || return 1
boxedwine_version="$(cat "$boxedwine_tools/../../project/emscripten/emsdk-version")" || return 1
if [[ ! "$boxedwine_version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "Invalid Emscripten version: $boxedwine_version" >&2
    return 1
fi

if [[ -n "${BOXEDWINE_EMSDK_ROOT:-}" ]]; then
    # An explicitly provided, preinstalled SDK is never modified.
    boxedwine_emsdk_dir="$BOXEDWINE_EMSDK_ROOT"
else
    boxedwine_sdks="${BOXEDWINE_EMSDK_HOME:-$HOME/boxedwine-emsdk}"
    # Apple's /usr/bin/python3 is 3.9 on our ARM Macs. emsdk 7 needs
    # Python 3.10+ even to download its own bundled interpreter.
    boxedwine_python="$(command -v python3)" || return 1
    if [[ "$OSTYPE" == darwin* && -x /opt/homebrew/bin/python3 ]]; then
        boxedwine_python=/opt/homebrew/bin/python3
    fi
    EMSDK_PYTHON="$boxedwine_python" "$boxedwine_python" "$boxedwine_tools/ensure-emsdk.py" \
        "$boxedwine_sdks" "$boxedwine_version" || return 1
    boxedwine_emsdk_dir="$boxedwine_sdks/$boxedwine_version"
fi
source "$boxedwine_emsdk_dir/emsdk_env.sh" || return 1
# Each managed SDK ships a populated, version-specific compiler cache.
# Don't pass an inherited cache across versions. An explicitly supplied
# shared SDK may be read-only, so give that case a per-user cache.
unset EM_CACHE
if [[ -n "${BOXEDWINE_EMSDK_ROOT:-}" ]]; then
    export EM_CACHE="${XDG_CACHE_HOME:-$HOME/.cache}/boxedwine/emscripten/$boxedwine_version"
fi
if [[ -n "${EMSDK_NODE:-}" ]]; then
    # emsdk can leave a previously activated Node first on PATH.
    export PATH="$(dirname "$EMSDK_NODE"):$PATH"
fi
if [[ -n "${EMSDK_PYTHON:-}" ]]; then
    # Make's build helpers need the SDK Python on macOS.
    export PATH="$(dirname "$EMSDK_PYTHON"):$PATH"
fi
boxedwine_emcc_version="$(emcc -dumpversion)" || return 1
if [[ "$boxedwine_emcc_version" != "$boxedwine_version" ]]; then
    echo "Expected Emscripten $boxedwine_version, found $boxedwine_emcc_version in $boxedwine_emsdk_dir" >&2
    return 1
fi
echo "Using Emscripten $boxedwine_version from $boxedwine_emsdk_dir"
