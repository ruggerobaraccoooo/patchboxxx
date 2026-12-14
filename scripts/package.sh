#!/bin/bash
# Builds Release and packs dist/Patchboxxx-<version>-macOS.zip (app + Install.command).
# The app keeps the signature the build gave it (local identity, or ad-hoc as a fallback).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD_DIR:-$ROOT/build}"
CMAKE="${CMAKE:-$(command -v cmake || echo "$HOME/tools/cmake-3.30.5-macos-universal/CMake.app/Contents/bin/cmake")}"
"$CMAKE" --build "$BUILD" -j10
APP="$BUILD/Patchboxxx_artefacts/Release/Patchboxxx.app"
codesign --verify --deep --strict "$APP"
VER="$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$APP/Contents/Info.plist")"
OUT="$ROOT/dist/Patchboxxx"
rm -rf "$ROOT/dist"; mkdir -p "$OUT"
ditto "$APP" "$OUT/Patchboxxx.app"
cp "$ROOT/packaging/macos/"* "$OUT/"
cp "$ROOT/LICENSE" "$OUT/LICENSE.txt"
(cd "$ROOT/dist" && ditto -c -k --norsrc --keepParent Patchboxxx "Patchboxxx-$VER-macOS.zip")
PKG="$ROOT/dist/Patchboxxx-$VER-macOS.zip"
echo "$PKG ($(du -h "$PKG" | cut -f1))"
