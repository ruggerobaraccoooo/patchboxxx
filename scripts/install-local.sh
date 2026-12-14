#!/bin/bash
# Rebuilds and installs Patchboxxx into /Applications on this Mac.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CMAKE="${CMAKE:-$(command -v cmake || echo "$HOME/tools/cmake-3.30.5-macos-universal/CMake.app/Contents/bin/cmake")}"
"$CMAKE" --build "$ROOT/build" -j10
osascript -e 'quit app "Patchboxxx"' 2>/dev/null || true
while pgrep -x Patchboxxx >/dev/null; do sleep 0.2; done
rm -rf /Applications/Patchboxxx.app
ditto "$ROOT/build/Patchboxxx_artefacts/Release/Patchboxxx.app" /Applications/Patchboxxx.app
echo "Installed /Applications/Patchboxxx.app"
