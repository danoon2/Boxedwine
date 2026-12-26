#!/bin/sh
set -eu

cd "$(dirname "$0")"
/usr/bin/python3 fetch_sdl.py
/usr/bin/python3 fetch_moltenvk.py
