#!/bin/bash
# Double-click in Finder to build CardPull.app.
cd "$(dirname "$0")" || exit 1
set -o pipefail
clear
echo "=== Building CardPull ==="
echo

finish() {
  echo
  read -r -p "Press Return to close this window. " _
  exit "$1"
}

# Apple's Command Line Tools provide the Swift compiler.
if ! xcode-select -p >/dev/null 2>&1 || ! xcrun --find swift >/dev/null 2>&1; then
  echo "Apple's Command Line Tools aren't installed yet."
  echo "A window will appear: click Install and wait for it to finish (a few minutes)."
  echo "Then double-click 'Build CardPull.command' again."
  xcode-select --install >/dev/null 2>&1
  finish 1
fi

LOG="build-log.txt"
if ./build_app.sh 2>&1 | tee "$LOG"; then
  echo
  echo "Done! CardPull.app is in the 'build' folder, which is now open in Finder."
  echo "Drag it to your Applications folder if you like."
  echo "First launch: right-click CardPull.app and choose Open (it isn't signed by Apple)."
  open -R "build/CardPull.app"
  finish 0
else
  echo
  echo "The build failed. The full output is saved in:"
  echo "  $(pwd)/$LOG"
  echo "Send that file to Claude to get it fixed, then double-click this file again."
  open -R "$LOG"
  finish 1
fi
