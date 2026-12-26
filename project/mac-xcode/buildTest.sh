#!/bin/sh
set -eu

cd "$(dirname "$0")"
mkdir -p bin
rm -rf bin/BoxedwineTest.app archiveTest.xcarchive
xcodebuild archive -workspace Boxedwine.xcworkspace -configuration Release \
    -scheme BoxedwineTest -destination "generic/platform=macOS" -archivePath archiveTest.xcarchive
mv archiveTest.xcarchive/Products/Applications/BoxedwineTest.app ./bin/
rm -rf archiveTest.xcarchive
