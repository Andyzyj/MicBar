#!/usr/bin/env bash
set -euo pipefail

if [[ $OSTYPE != darwin* ]]; then
    printf '%s\n' 'Build MicBar for macOS on a Mac with the Xcode Command Line Tools.' >&2
    exit 1
fi

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
src="$root/macos"
dist="$root/dist"
sdk=$(xcrun --sdk macosx --show-sdk-path)
swiftc=$(xcrun --sdk macosx --find swiftc)
stage=$(mktemp -d "${TMPDIR:-/tmp}/micbar-build.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT

app="$stage/MicBar.app"
mkdir -p "$app/Contents/MacOS"
cp "$src/Info.plist" "$app/Contents/Info.plist"
plutil -lint "$app/Contents/Info.plist"

"$swiftc" -sdk "$sdk" -target "$(uname -m)-apple-macos13.0" -swift-version 5 -O \
    "$src/Meter.swift" "$src/Transparency.swift" "$src/MeterTests.swift" -o "$stage/MeterTests"
"$stage/MeterTests"

for arch in arm64 x86_64; do
    "$swiftc" -sdk "$sdk" -target "$arch-apple-macos13.0" -swift-version 5 -parse-as-library -O -whole-module-optimization \
        "$src/main.swift" "$src/Meter.swift" "$src/Microphone.swift" "$src/Overlay.swift" "$src/Transparency.swift" \
        -o "$stage/MicBar-$arch"
done

executable="$app/Contents/MacOS/MicBar"
xcrun lipo -create "$stage/MicBar-arm64" "$stage/MicBar-x86_64" -output "$executable"
xcrun lipo "$executable" -verify_arch arm64 x86_64
codesign --force --sign - --timestamp=none "$app"
codesign --verify --strict "$app"

archive="MicBar-macOS-universal.zip"
/usr/bin/ditto -c -k --keepParent "$app" "$stage/$archive"
/usr/bin/unzip -tq "$stage/$archive"
mkdir -p "$dist"
mv -f "$stage/$archive" "$dist/$archive"
printf '%s\n' "$dist/$archive"
