#!/bin/bash
# Builds "build/Card Pull.app" and build/cardpull (command-line tool).
# Requires Xcode or the Xcode Command Line Tools (Swift 5.7+), macOS 13+.
#   ./build_app.sh                    native architecture
#   ./build_app.sh universal          Apple silicon + Intel
#   ./build_app.sh --install          also install to /Applications (or ~/Applications)
set -euo pipefail
cd "$(dirname "$0")"

ARCHS=()
INSTALL=0
for arg in "$@"; do
  case "$arg" in
    universal) ARCHS=(--arch arm64 --arch x86_64) ;;
    --install) INSTALL=1 ;;
    *) echo "unknown option: $arg" >&2; exit 2 ;;
  esac
done

# The number this build reports: the higher of VERSION and the release tag it's built on.
VERSION="$(sh tools/build_version.sh)"
VDEF=(-Xcc "-DCP_VERSION_BUILD=$VERSION")
swift build -c release ${ARCHS[@]+"${ARCHS[@]}"} "${VDEF[@]}" --product CardPullApp
swift build -c release ${ARCHS[@]+"${ARCHS[@]}"} "${VDEF[@]}" --product cardpull
BIN="$(swift build -c release ${ARCHS[@]+"${ARCHS[@]}"} "${VDEF[@]}" --show-bin-path)"

APP="build/Card Pull.app"
rm -rf "$APP" build/AppIcon.iconset
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" build/AppIcon.iconset
cp "$BIN/CardPullApp" "$APP/Contents/MacOS/CardPull"
cp Resources/Info.plist "$APP/Contents/Info.plist"

# Stamp the build: commit, build number, and where the source lives (used by
# the app's "Check for Updates…" menu item).
PLIST="$APP/Contents/Info.plist"
COMMIT="$(git rev-parse --short HEAD 2>/dev/null || echo local)"
COUNT="$(git rev-list --count HEAD 2>/dev/null || echo 1)"
/usr/libexec/PlistBuddy -c "Set :CFBundleVersion $COUNT" "$PLIST"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $VERSION" "$PLIST"
/usr/libexec/PlistBuddy -c "Add :CardPullCommit string $COMMIT" "$PLIST"
/usr/libexec/PlistBuddy -c "Add :CardPullSourceDir string $(pwd)" "$PLIST"

for s in 16 32 128 256 512; do
  sips -z $s $s Resources/AppIcon-1024.png --out "build/AppIcon.iconset/icon_${s}x${s}.png" >/dev/null
  d=$((s * 2))
  sips -z $d $d Resources/AppIcon-1024.png --out "build/AppIcon.iconset/icon_${s}x${s}@2x.png" >/dev/null
done
iconutil -c icns build/AppIcon.iconset -o "$APP/Contents/Resources/AppIcon.icns"

cp "$BIN/cardpull" build/cardpull
codesign --force --deep --sign - "$APP" >/dev/null 2>&1 || true

echo "Built $(pwd)/$APP (version $VERSION, build $COUNT, $COMMIT)"
echo "Built $(pwd)/build/cardpull"

if [[ $INSTALL == 1 ]]; then
  DEST=/Applications
  if [[ ! -w "$DEST" ]]; then DEST="$HOME/Applications"; mkdir -p "$DEST"; fi
  if pgrep -xq CardPull; then
    osascript -e 'quit app id "local.cardpull.converter"' >/dev/null 2>&1 || true
    for _ in 1 2 3 4 5 6 7 8 9 10; do pgrep -xq CardPull || break; sleep 0.5; done
  fi
  rm -rf "$DEST/CardPull.app" "$DEST/Card Pull.app"     # the old name too
  ditto "$APP" "$DEST/Card Pull.app"
  echo "$DEST/Card Pull.app" > build/installed-path.txt
  echo "Installed $DEST/Card Pull.app"
fi
