#!/bin/bash
# Installs Patchboxxx into /Applications and clears the macOS download flag
# (the app is not notarised, so Gatekeeper would otherwise refuse to open it).
cd "$(dirname "$0")"
set -e
osascript -e 'quit app "Patchboxxx"' 2>/dev/null || true
rm -rf "/Applications/Patchboxxx.app"
cp -R "Patchboxxx.app" /Applications/
xattr -dr com.apple.quarantine "/Applications/Patchboxxx.app" 2>/dev/null || true
echo
echo "Installed /Applications/Patchboxxx.app"
echo "On first launch macOS asks for Microphone and System Audio Recording access: allow both."
echo "You can close this window."
open "/Applications/Patchboxxx.app"
