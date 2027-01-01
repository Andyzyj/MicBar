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
export SDKROOT="$sdk"
swiftc=$(xcrun --sdk macosx --find swiftc)
stage=$(mktemp -d "${TMPDIR:-/tmp}/micbar-build.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT

app="$stage/MicBar.app"
mkdir -p "$app/Contents/MacOS"
cp "$src/Info.plist" "$app/Contents/Info.plist"
plutil -lint "$app/Contents/Info.plist"

flags=(-sdk "$sdk" -swift-version 5 -O)
IFS=. read -r sdk_major sdk_minor _ <<< "$(xcrun --sdk macosx --show-sdk-version)"
if (( sdk_major < 14 || (sdk_major == 14 && sdk_minor < 2) )); then
    flags+=(-D LEGACY_COREAUDIO_SDK)
    printf '%s\n' 'Building without the microphone usage indicator. Use macOS SDK 14.2 or later to include it.' >&2
fi
if (( sdk_major >= 26 )); then
    flags+=(-D LIQUID_GLASS_SDK)
fi

common=("$src/Meter.swift" "$src/InputMute.swift" "$src/MonitorState.swift" "$src/Transparency.swift")
"$swiftc" "${flags[@]}" -target "$(uname -m)-apple-macos13.0" \
    "${common[@]}" "$src/MeterTests.swift" -o "$stage/MeterTests"
"$stage/MeterTests"

if [[ ${CI:-} == true ]]; then
    "$swiftc" "${flags[@]}" -target "$(uname -m)-apple-macos13.0" \
        "${common[@]}" "$src/Overlay.swift" "$src/OverlayTests.swift" -o "$stage/OverlayTests"
    "$stage/OverlayTests"
fi

for arch in arm64 x86_64; do
    "$swiftc" "${flags[@]}" -target "$arch-apple-macos13.0" -parse-as-library -whole-module-optimization \
        "${common[@]}" "$src/main.swift" "$src/Microphone.swift" "$src/Overlay.swift" \
        -o "$stage/MicBar-$arch"
    linked_sdk=$(xcrun otool -l "$stage/MicBar-$arch" | awk '$1 == "cmd" { build = $2 == "LC_BUILD_VERSION" } build && $1 == "sdk" { print $2 }')
    if [[ ${linked_sdk%%.*} != "$sdk_major" ]]; then
        printf '%s\n' "$arch linked against SDK $linked_sdk, expected macOS $sdk_major." >&2
        exit 1
    fi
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
