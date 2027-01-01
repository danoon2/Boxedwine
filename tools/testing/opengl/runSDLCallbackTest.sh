#!/bin/bash
set -euo pipefail
repo=$(cd "$(dirname "$0")/../../.." && pwd)
output=${1:-"$repo/tmp/sdl-callback-test"}
mkdir -p "$output"
output=$(cd "$output" && pwd)
cd "$repo"
binary="$output/SDLCallbackTest"
compiler=${CXX:-g++}
flags=(-DBOXEDWINE_64)
link=(-Wl,--gc-sections)
runner=(timeout 20s)
case "${SDL_BACKEND:-sdl3}" in
  sdl3)
    package=sdl3
    cflags=$(pkg-config --cflags "$package")
    libs=$(pkg-config --libs "$package")
    read -ra includes <<< "$cflags"
    read -ra libraries <<< "$libs"
    flags+=("${includes[@]}")
    link+=("${libraries[@]}")
    ;;
  mac-sdl3)
    python3 project/mac-xcode/fetch_sdl.py
    flags+=(-F"$repo/lib/mac")
    link=(-Wl,-dead_strip -framework SDL3 -Wl,-rpath,"$repo/lib/mac")
    runner=(env)
    ;;
  wasm-sdl3)
    compiler=em++
    flags=(--use-port=sdl3 -fexceptions)
    link=(-sEXIT_RUNTIME=1
          -Wl,--wrap=em_proxying_queue_create,--wrap=emscripten_proxy_async)
    binary+=.js
    runner=(timeout 30s node)
    ;;
  *) echo "Unknown SDL_BACKEND: $SDL_BACKEND" >&2; exit 2 ;;
esac
if [[ ${SANITIZE:-0} == 1 ]]; then
  flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
build_and_run() {
  local target=$1
  shift
  "$compiler" -std=c++20 -O1 -g -pthread -ffunction-sections -fdata-sections \
    -DBOXEDWINE_MULTI_THREADED "${flags[@]}" \
    -I. -Iinclude -Ilib/asmjit -Ilib/glew/include -Ilib/imgui -Ilib/simde -Ilib/pugixml/src -Ilib/zlib \
    tools/testing/opengl/SDLCallbackTest.cpp \
    platform/sdl/knativethread.cpp platform/sdl/sdlcallback.cpp \
    source/util/synchronization.cpp source/util/bstring.cpp \
    "${link[@]}" "$@" -o "$target"
  "${runner[@]}" "$target"
  if [[ ${SDL_BACKEND:-sdl3} == wasm-sdl3 ]]; then
    # Queue creation is attempted once per module, so use a fresh instance.
    "${runner[@]}" "$target" --no-wake-queue
  fi
}

if [[ ${SDL_BACKEND:-sdl3} == wasm-sdl3 ]]; then
  build_and_run "$binary" -sPTHREAD_POOL_SIZE=3
  # Reserve an extra worker for main() and the SDL loop in the proxied build.
  build_and_run "$output/SDLCallbackTestProxied.js" -sPTHREAD_POOL_SIZE=4 -sPROXY_TO_PTHREAD=1 -DSDL_TEST_PROXIED_MAIN
else
  build_and_run "$binary"
fi
