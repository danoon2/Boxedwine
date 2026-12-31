#!/bin/sh
set -eu

cd "$(dirname "$0")"
mkdir -p bin
rm -rf bin/BoxedwineAutomation.app archive.xcarchive
xcodebuild archive -workspace Boxedwine.xcworkspace -configuration Release \
    -scheme BoxedwineAutomation -destination "generic/platform=macOS" -archivePath archive.xcarchive
mv archive.xcarchive/Products/Applications/BoxedwineAutomation.app ./bin/
rm -rf archive.xcarchive
