#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
EMSCRIPTEN_DIR="$ROOT_DIR/project/emscripten"

SITE_DIR="${LOCAL_BUILD_SITE_DIR:-$ROOT_DIR/project/linux/Deploy/LocalBuildSite}"
MIRROR_URL="${BUILD_SITE_MIRROR_URL:-https://boxedwine.org/builds/}"
LOCAL_PUBLIC_URL="${BUILD_SITE_PUBLIC_URL:-}"
TITLE="${BUILD_SITE_TITLE:-Boxedwine Local Builds}"
EMSDK_DIR="${EMSDK_DIR:-}"
BUILDFILES_DIR="${BUILDFILES_DIR:-/var/www/buildfiles}"
BOXEDWINE_ZIP_URL="${BOXEDWINE_ZIP_URL:-https://boxedwine.org/v2/76/TinyCore15Wine11.0-web.zip}"
DEMO_ROOT_CONFIG="${BUILD_SITE_DEMO_ROOT_CONFIG:-$ROOT_DIR/tools/buildWine/webgl_filesystems.json}"
HOST="${HOST:-127.0.0.1}"
PORT="${PORT:-8000}"
BUILD_NUMBER="${BUILD_NUMBER:-$(date -u +%Y%m%d%H%M%S)}"
BUILD_RESULT="${BUILD_RESULT:-LOCAL}"
KEEP="${BUILD_SITE_KEEP:-5}"
SKIP_SYNC="${LOCAL_BUILD_SITE_SKIP_SYNC:-0}"
SKIP_BUILD="${LOCAL_BUILD_SITE_SKIP_BUILD:-0}"
CLEAN_BUILD="${LOCAL_BUILD_SITE_CLEAN_BUILD:-0}"
NO_SERVER="${LOCAL_BUILD_SITE_NO_SERVER:-0}"
DRY_RUN=0

BRANCH_NAME="${BRANCH_NAME:-$(git -C "$ROOT_DIR" rev-parse --abbrev-ref HEAD 2>/dev/null || echo local)}"
GIT_COMMIT="${GIT_COMMIT:-$(git -C "$ROOT_DIR" rev-parse HEAD 2>/dev/null || true)}"
DEMO_SOURCE="${BUILD_SITE_DEMOS_SOURCE:-$SITE_DIR/demos/apps}"
SINGLE_THREADED_DIR="${BUILD_SITE_SINGLE_THREADED_DIR:-$EMSCRIPTEN_DIR/Deploy/Web/SingleThreaded}"
MULTI_THREADED_DIR="${BUILD_SITE_MULTI_THREADED_DIR:-$EMSCRIPTEN_DIR/Deploy/Web/MultiThreaded}"
SINGLE_THREADED_JIT_DIR="${BUILD_SITE_SINGLE_THREADED_JIT_DIR:-$EMSCRIPTEN_DIR/Deploy/Web/SingleThreadedJit}"
MULTI_THREADED_JIT_DIR="${BUILD_SITE_MULTI_THREADED_JIT_DIR:-$EMSCRIPTEN_DIR/Deploy/Web/MultiThreadedJit}"

usage() {
    cat <<EOF
Usage: tools/jenkins/local-build-site.sh [options]

Build the local Boxedwine demo website without publishing it.

Options:
  --site-dir DIR        Local website directory (default: $SITE_DIR)
  --mirror-url URL      Public site to mirror when BUILD_SITE_REMOTE is unset
                        (default: $MIRROR_URL)
  --branch NAME         Branch name recorded in the generated site
  --build-number NUM    Build number recorded in the generated site
  --emsdk DIR           Use an explicit SDK instead of the branch pin
  --buildfiles-dir DIR  Extra web build files copied like Jenkins
                        (default: $BUILDFILES_DIR)
  --demo-root-config FILE
                        Pinned filesystem manifest used to validate demo roots
                        (default: $DEMO_ROOT_CONFIG)
  --host HOST           Local server host (default: $HOST)
  --port PORT           Local server port (default: $PORT)
  --skip-sync           Reuse the existing local website directory
  --skip-build          Reuse existing Emscripten Deploy/Web outputs
  --clean-build         Recompile from scratch instead of reusing objects
  --no-server           Generate the site but do not start a serve
  --dry-run             Print the workflow without changing files
  -h, --help            Show this help

If BUILD_SITE_REMOTE is set, the script uses rsync from that remote. Otherwise
it falls back to wget mirroring $MIRROR_URL.
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --site-dir)
            SITE_DIR="$2"
            DEMO_SOURCE="${BUILD_SITE_DEMOS_SOURCE:-$SITE_DIR/demos/apps}"
            shift 2
            ;;
        --mirror-url)
            MIRROR_URL="$2"
            shift 2
            ;;
        --branch)
            BRANCH_NAME="$2"
            shift 2
            ;;
        --build-number)
            BUILD_NUMBER="$2"
            shift 2
            ;;
        --emsdk)
            EMSDK_DIR="$2"
            shift 2
            ;;
        --buildfiles-dir)
            BUILDFILES_DIR="$2"
            shift 2
            ;;
        --demo-root-config)
            DEMO_ROOT_CONFIG="$2"
            shift 2
            ;;
        --host)
            HOST="$2"
            shift 2
            ;;
        --port)
            PORT="$2"
            shift 2
            ;;
        --skip-sync)
            SKIP_SYNC=1
            shift
            ;;
        --skip-build)
            SKIP_BUILD=1
            shift
            ;;
        --clean-build)
            CLEAN_BUILD=1
            shift
            ;;
        --no-server)
            NO_SERVER=1
            shift
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if [ "$SKIP_BUILD" = "1" ] && [ "$CLEAN_BUILD" = "1" ]; then
    echo "--skip-build and --clean-build cannot be combined." >&2
    exit 2
fi

time_phase() {
    local phase="$1"
    shift
    if [ "$DRY_RUN" = "1" ]; then
        echo "+ measure $phase"
        "$@"
        return
    fi
    local started=$SECONDS
    # Keep errexit active inside called functions. A failed phase stays fatal.
    "$@"
    printf 'BUILD_TIMING phase=%s seconds=%s\n' "$phase" "$((SECONDS - started))"
}

require_command() {
    if ! command -v "$1" >/dev/null 2>&1; then
        echo "$1 is required but was not found in PATH." >&2
        exit 1
    fi
}

run() {
    echo "+ $*"
    if [ "$DRY_RUN" != "1" ]; then
        "$@"
    fi
}

mirror_site() {
    if [ "$SKIP_SYNC" = "1" ]; then
        echo "Skipping site sync; using $SITE_DIR"
        return
    fi

    run mkdir -p "$SITE_DIR"

    if [ -n "${BUILD_SITE_REMOTE:-}" ]; then
        require_command rsync
        RSYNC_ARGS=()
        if [ -n "${BUILD_SITE_SSH_KEY:-}" ]; then
            RSYNC_ARGS=(-e "ssh -i ${BUILD_SITE_SSH_KEY}")
        fi
        echo "Syncing existing build site from $BUILD_SITE_REMOTE"
        if [ "$DRY_RUN" = "1" ]; then
            echo "+ rsync -az ${RSYNC_ARGS[*]} ${BUILD_SITE_REMOTE}/ $SITE_DIR/"
        else
            rsync -az "${RSYNC_ARGS[@]}" "${BUILD_SITE_REMOTE}/" "$SITE_DIR/" || true
        fi
        return
    fi

    require_command wget
    echo "Mirroring existing build site from $MIRROR_URL"
    mirror_with_wget "$MIRROR_URL"
    mirror_with_wget "${MIRROR_URL%/}/demos/"
    hydrate_demo_apps_from_mirror
}

mirror_with_wget() {
    local url="$1"
    local wget_args=(
        --mirror
        --page-requisites
        --convert-links
        --adjust-extension
        --no-parent
        --no-host-directories
        --cut-dirs=1
        --directory-prefix "$SITE_DIR"
        "$url"
    )

    echo "Fetching $url"
    echo "+ wget ${wget_args[*]}"
    if [ "$DRY_RUN" = "1" ]; then
        return
    fi
    wget "${wget_args[@]}" || echo "Warning: wget reported missing URLs while mirroring $url; continuing with downloaded files."
}

hydrate_demo_apps_from_mirror() {
    local demos_index="$SITE_DIR/demos/index.html"
    local apps_dir="$SITE_DIR/demos/apps"
    local apps_url="${MIRROR_URL%/}/demos/apps"

    if [ ! -f "$demos_index" ]; then
        return
    fi

    mkdir -p "$apps_dir"

    echo "Hydrating demo app zips from $apps_url"
    if [ "$DRY_RUN" = "1" ]; then
        echo "+ parse $demos_index for root/app/overlay zip parameters"
        echo "+ wget -N changed demo zips and demos.json into $apps_dir"
        return
    fi

    python3 - "$demos_index" <<'PY' | while IFS= read -r zip_name; do
import html
import re
import sys
from pathlib import Path
from urllib.parse import parse_qsl, unquote

text = Path(sys.argv[1]).read_text(encoding="utf-8", errors="ignore")
zips = set()
for href in re.findall(r'href="([^"]+)"', text):
    decoded = html.unescape(unquote(href))
    if "?" not in decoded:
        continue
    query = decoded.split("?", 1)[1]
    if query.endswith(".html"):
        query = query[:-5]
    for key, value in parse_qsl(query, keep_blank_values=True):
        if key in {"app", "overlay"} and value.endswith(".zip"):
            zips.add(value)
for zip_name in sorted(zips):
    print(zip_name)
PY
        case "$zip_name" in
            boxedwine*.zip)
                continue
                ;;
            *)
                wget -N -P "$apps_dir" "$apps_url/$zip_name"
                ;;
        esac
    done

    wget -N -P "$apps_dir" "$apps_url/demos.json" || true
}

ensure_boxedwine_zips() {
    local apps_dir="$1"

    echo "Downloading TinyCore15Wine11.0-web.zip from $BOXEDWINE_ZIP_URL"
    if [ "$DRY_RUN" = "1" ]; then
        echo "+ mkdir -p $apps_dir"
        echo "+ wget -O $apps_dir/TinyCore15Wine11.0-web.zip $BOXEDWINE_ZIP_URL"
        return
    fi

    mkdir -p "$apps_dir"
    wget -O "$apps_dir/TinyCore15Wine11.0-web.zip" "$BOXEDWINE_ZIP_URL"
}

validate_demo_roots() {
    require_command python3
    run "$ROOT_DIR/tools/jenkins/build_site.py" \
        --site-dir "$SITE_DIR" \
        --demo-source "$DEMO_SOURCE" \
        --demo-root-config "$DEMO_ROOT_CONFIG" \
        --validate-demo-roots-only
}

copy_web_build() {
    local build_dir="$1"
    local destination_dir="$2"

    run rm -rf "$destination_dir"
    run mkdir -p "$destination_dir"

    run cp "$build_dir/boxedwine.html" "$destination_dir/"
    run cp "$EMSCRIPTEN_DIR/boxedwine.css" "$destination_dir/"
    run cp "$EMSCRIPTEN_DIR/boxedwine-shell.js" "$destination_dir/"
    run cp "$EMSCRIPTEN_DIR/fsfs.js" "$destination_dir/"
    run cp "$build_dir/boxedwine.js" "$destination_dir/"
    run cp "$build_dir/boxedwine.wasm" "$destination_dir/"

    if [ -d "$BUILDFILES_DIR" ] && compgen -G "$BUILDFILES_DIR/*" >/dev/null; then
        run cp "$BUILDFILES_DIR"/* "$destination_dir/"
    else
        echo "Warning: $BUILDFILES_DIR is missing or empty; skipping Jenkins buildfiles copy."
    fi
}

build_emscripten() {
    if [ "$SKIP_BUILD" = "1" ]; then
        echo "Skipping Emscripten build; using existing Emscripten Deploy/Web outputs"
        return
    fi

    require_command make
    local sdk_env="$ROOT_DIR/tools/jenkins/emscripten-env.sh"
    if [ -n "$EMSDK_DIR" ]; then
        sdk_env="$EMSDK_DIR/emsdk_env.sh"
    fi
    if [ ! -f "$sdk_env" ]; then
        echo "Could not find $sdk_env" >&2
        exit 1
    fi

    if [ "$DRY_RUN" = "1" ]; then
        echo "+ source $sdk_env"
        echo "+ cd $EMSCRIPTEN_DIR"
        echo "+ rm -rf Deploy/Web"
        if [ "$CLEAN_BUILD" = "1" ]; then
            echo "+ make clean"
        fi
        echo "+ make release BUILD_PHASE=compile"
        echo "+ make release BUILD_PHASE=all"
        echo "+ copy Build/Release to $SINGLE_THREADED_DIR"
        echo "+ make multiThreaded BUILD_PHASE=compile"
        echo "+ make multiThreaded BUILD_PHASE=all"
        echo "+ copy Build/MultiThreaded to $MULTI_THREADED_DIR"
        echo "+ make jit BUILD_PHASE=compile"
        echo "+ make jit BUILD_PHASE=all"
        echo "+ copy Build/Jit to $SINGLE_THREADED_JIT_DIR"
        echo "+ make multiThreadedJit BUILD_PHASE=compile"
        echo "+ make multiThreadedJit BUILD_PHASE=all"
        echo "+ copy Build/MultiThreadedJit to $MULTI_THREADED_JIT_DIR"
        return
    fi

    # shellcheck source=/dev/null
    source "$sdk_env"
    cd "$EMSCRIPTEN_DIR"
    rm -rf Deploy/Web
    if [ "$CLEAN_BUILD" = "1" ]; then
        time_phase clean make clean
    fi
    time_phase release-compile make release BUILD_PHASE=compile
    time_phase release-link make release BUILD_PHASE=all
    if [ ! -f "Build/Release/boxedwine.wasm" ]; then
        echo "Build/Release/boxedwine.wasm was not created." >&2
        exit 1
    fi
    time_phase release-copy copy_web_build "$EMSCRIPTEN_DIR/Build/Release" "$SINGLE_THREADED_DIR"
    time_phase multiThreaded-compile make multiThreaded BUILD_PHASE=compile
    time_phase multiThreaded-link make multiThreaded BUILD_PHASE=all
    if [ ! -f "Build/MultiThreaded/boxedwine.wasm" ]; then
        echo "Build/MultiThreaded/boxedwine.wasm was not created." >&2
        exit 1
    fi
    time_phase multiThreaded-copy copy_web_build "$EMSCRIPTEN_DIR/Build/MultiThreaded" "$MULTI_THREADED_DIR"
    time_phase jit-compile make jit BUILD_PHASE=compile
    time_phase jit-link make jit BUILD_PHASE=all
    if [ ! -f "Build/Jit/boxedwine.wasm" ]; then
        echo "Build/Jit/boxedwine.wasm was not created." >&2
        exit 1
    fi
    time_phase jit-copy copy_web_build "$EMSCRIPTEN_DIR/Build/Jit" "$SINGLE_THREADED_JIT_DIR"
    time_phase multiThreadedJit-compile make multiThreadedJit BUILD_PHASE=compile
    time_phase multiThreadedJit-link make multiThreadedJit BUILD_PHASE=all
    if [ ! -f "Build/MultiThreadedJit/boxedwine.wasm" ]; then
        echo "Build/MultiThreadedJit/boxedwine.wasm was not created." >&2
        exit 1
    fi
    time_phase multiThreadedJit-copy copy_web_build "$EMSCRIPTEN_DIR/Build/MultiThreadedJit" "$MULTI_THREADED_JIT_DIR"
}

generate_site() {
    if [ "$DRY_RUN" != "1" ]; then
        if [ ! -d "$DEMO_SOURCE" ]; then
            echo "Demo source not found: $DEMO_SOURCE" >&2
            echo "Run without --skip-sync, set BUILD_SITE_REMOTE, or set BUILD_SITE_DEMOS_SOURCE." >&2
            exit 1
        fi
        if [ ! -d "$SINGLE_THREADED_DIR" ] ||
            [ ! -d "$MULTI_THREADED_DIR" ] ||
            [ ! -d "$SINGLE_THREADED_JIT_DIR" ] ||
            [ ! -d "$MULTI_THREADED_JIT_DIR" ]; then
            echo "Emscripten web outputs are missing." >&2
            echo "Expected: $SINGLE_THREADED_DIR, $MULTI_THREADED_DIR, $SINGLE_THREADED_JIT_DIR, and $MULTI_THREADED_JIT_DIR" >&2
            exit 1
        fi
    fi

    require_command python3
    run "$ROOT_DIR/tools/jenkins/build_site.py" \
        --site-dir "$SITE_DIR" \
        --title "$TITLE" \
        --branch "$BRANCH_NAME" \
        --build-number "$BUILD_NUMBER" \
        --result "$BUILD_RESULT" \
        --commit "$GIT_COMMIT" \
        --commit-url "${GIT_URL:-}" \
        --build-url "${BUILD_URL:-}" \
        --public-url "$LOCAL_PUBLIC_URL" \
        --demo-source "$DEMO_SOURCE" \
        --demo-root-config "$DEMO_ROOT_CONFIG" \
        --single-threaded-dir "$SINGLE_THREADED_DIR" \
        --multi-threaded-dir "$MULTI_THREADED_DIR" \
        --single-threaded-jit-dir "$SINGLE_THREADED_JIT_DIR" \
        --multi-threaded-jit-dir "$MULTI_THREADED_JIT_DIR" \
        --keep "$KEEP" \
        --skip-prune-removed-demo-branches
}

start_server() {
    if [ "$NO_SERVER" = "1" ]; then
        echo "Local build site generated at $SITE_DIR"
        return
    fi

    require_command node
    echo "Serving $SITE_DIR at http://$HOST:$PORT/"
    echo "COOP/COEP headers are provided by project/emscripten/server.mjs."
    run node "$EMSCRIPTEN_DIR/server.mjs" --root "$SITE_DIR" --port "$PORT" --host "$HOST"
}

time_phase site-sync mirror_site
time_phase root-download ensure_boxedwine_zips "$DEMO_SOURCE"
time_phase root-validation validate_demo_roots
build_emscripten
time_phase site-generation generate_site
start_server
