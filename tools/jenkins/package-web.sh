#!/bin/bash
# Run from project/emscripten after building the four browser targets.
set -euo pipefail
: "${BUILD_NUMBER:?Set the Jenkins build number}" "${EMSDK:?Activate the Emscripten SDK}"
cache="${XDG_CACHE_HOME:-$HOME/.cache}/boxedwine/web"
mkdir -p "$cache"
work=$(mktemp -d "$cache/build.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

fetch() {
    curl --fail --show-error --silent --location --proto '=https' --retry 3 \
        --connect-timeout 20 --max-time 300 --output "$2" "$1"
}

# os.OpenRoot requires Go 1.24. Keep the fallback SDK private to the worker.
export GOTOOLCHAIN=local
if ! go env GOVERSION 2>/dev/null | grep -Eq '^go1\.(2[4-9]|[3-9][0-9])([.]|$)'; then
    version=1.27.5
    sdk="$cache/go$version.linux-amd64"
    if [[ $(uname -sm) != "Linux x86_64" ]]; then
        echo 'Install Go 1.24 or newer to build the Web launchers on this host.' >&2
        exit 1
    fi
    if [[ ! -x "$sdk/bin/go" ]]; then
        echo "Caching Go $version for the Web launchers"
        fetch "https://go.dev/dl/go$version.linux-amd64.tar.gz" "$work/sdk.tar.gz"
        echo "174b28eaedab04ef98bf14ee72d24122d14f66fcde618c76028b61d9f88fff91  $work/sdk.tar.gz" | sha256sum -c -
        tar -xzf "$work/sdk.tar.gz" -C "$work"
        # A concurrent build may have finished populating the cache first.
        mv -T "$work/go" "$sdk" || test -x "$sdk/bin/go"
    fi
    export GOROOT="$sdk" PATH="$sdk/bin:$PATH"
fi
sh web-release/runner/build.sh Build/WebLaunchers

pinball="${BOXEDWINE_PINBALL_ZIP:-$cache/pinball.zip}"
if [[ -z "${BOXEDWINE_PINBALL_ZIP:-}" && ! -f "$pinball" ]]; then
    pinball="$work/pinball.zip"
    fetch https://boxedwine.org/builds/demos/apps/pinball.zip "$pinball"
fi
python3 web-release/package.py --build Build --build-number "$BUILD_NUMBER" --jenkins-output Deploy/Web \
    --launchers Build/WebLaunchers --pinball "$pinball" \
    --emscripten-license "$EMSDK/upstream/emscripten/LICENSE"
# Only cache Pinball after package.py has checked its SHA-256 and ZIP contents.
if [[ "$pinball" == "$work/pinball.zip" ]]; then
    mv "$pinball" "$cache/pinball.zip"
fi
