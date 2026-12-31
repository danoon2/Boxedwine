#!/bin/sh
# Build on Linux or macOS with Go 1.24+ and no external packages.
set -eu
dest=${1:?Specify a directory for the launchers}
mkdir -p "$dest"
dest=$(cd "$dest" && pwd)
cd "$(dirname "$0")"
export CGO_ENABLED=0
go test main.go filesystem.go main_test.go filesystem_test.go
for target in windows-amd64 windows-arm64 linux-amd64 linux-arm64 darwin-arm64; do
    os=${target%-*}
    arch=${target#*-}
    suffix=
    if [ "$os" = windows ]; then suffix=.exe; fi
    echo "Building $os/$arch"
    GOOS=$os GOARCH=$arch go build -trimpath -ldflags="-s -w" -o "$dest/$target$suffix" main.go filesystem.go
done
cp "$(go env GOROOT)/LICENSE" "$dest/Go-LICENSE.txt"
