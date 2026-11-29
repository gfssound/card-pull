#!/bin/bash
# Builds build/CardPull.app and build/cardpull (command-line tool).
# Requires Xcode or the Xcode Command Line Tools (Swift 5.7+), macOS 13+.
#   ./build_app.sh            native architecture
#   ./build_app.sh universal  Apple silicon + Intel
set -euo pipefail
cd "$(dirname "$0")"

ARCHS=()
if [[ "${1:-}" == "universal" ]]; then ARCHS=(--arch arm64 --arch x86_64); fi

swift build -c release ${ARCHS[@]+"${ARCHS[@]}"} --product CardPullApp
swift build -c release ${ARCHS[@]+"${ARCHS[@]}"} --product cardpull
BIN="$(swift build -c release ${ARCHS[@]+"${ARCHS[@]}"} --show-bin-path)"

APP=build/CardPull.app
rm -rf "$APP" build/AppIcon.iconset
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" build/AppIcon.iconset
cp "$BIN/CardPullApp" "$APP/Contents/MacOS/CardPull"
cp Resources/Info.plist "$APP/Contents/Info.plist"

for s in 16 32 128 256 512; do
  sips -z $s $s Resources/AppIcon-1024.png --out "build/AppIcon.iconset/icon_${s}x${s}.png" >/dev/null
  d=$((s * 2))
  sips -z $d $d Resources/AppIcon-1024.png --out "build/AppIcon.iconset/icon_${s}x${s}@2x.png" >/dev/null
done
iconutil -c icns build/AppIcon.iconset -o "$APP/Contents/Resources/AppIcon.icns"

cp "$BIN/cardpull" build/cardpull
codesign --force --deep --sign - "$APP" >/dev/null 2>&1 || true

echo "Built $(pwd)/$APP"
echo "Built $(pwd)/build/cardpull"
