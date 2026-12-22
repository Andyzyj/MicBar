#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
case "$(uname -m)" in
    x86_64) arch=x86_64 ;;
    aarch64) arch=aarch64 ;;
    *) printf 'Unsupported Linux architecture: %s\n' "$(uname -m)" >&2; exit 1 ;;
esac

stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
packages=(gtk+-3.0 libpulse-mainloop-glib)
cflags=$(pkg-config --cflags "${packages[@]}")
libs=$(pkg-config --libs "${packages[@]}")
read -r -a includes <<< "$cflags"
read -r -a libraries <<< "$libs"
cxx=${CXX:-g++}
flags=(-std=c++17 -O2 -Wall -Wextra -Wpedantic)

"$cxx" "${flags[@]}" -UNDEBUG "$root/linux/meter_test.cpp" -o "$stage/meter_test"
"$stage/meter_test"
"$cxx" "${flags[@]}" "${includes[@]}" "$root/linux/main.cpp" "$root/linux/audio.cpp" \
    -o "$stage/MicBar" "${libraries[@]}"
"$stage/MicBar" --version

mkdir -p -- "$root/dist"
archive="$root/dist/MicBar-Linux-$arch.tar.gz"
tar -czf "$archive" -C "$stage" MicBar -C "$root" LICENSE
printf '%s\n' "$archive"
