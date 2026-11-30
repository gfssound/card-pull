#!/bin/bash
# Double-click in Finder to build Card Pull and install it in Applications.
cd "$(dirname "$0")" || exit 1
set -o pipefail
clear
echo "=== Building Card Pull ==="
echo

finish() {
  echo
  read -r -p "Press Return to close this window. " _
  exit "$1"
}

# Apple's Command Line Tools provide the Swift compiler and git.
if ! xcode-select -p >/dev/null 2>&1 || ! xcrun --find swift >/dev/null 2>&1; then
  echo "Apple's Command Line Tools aren't installed yet."
  echo "A window will appear: click Install and wait for it to finish (a few minutes)."
  echo "Then double-click 'Build Card Pull.command' again."
  xcode-select --install >/dev/null 2>&1
  finish 1
fi

LOG="build-log.txt"
if ./build_app.sh --install 2>&1 | tee "$LOG"; then
  APP="$(cat build/installed-path.txt)"
  echo
  echo "Done! Card Pull is installed at $APP and is opening now."
  echo "First launch: if macOS says it can't be opened, right-click Card Pull in"
  echo "Applications and choose Open (it isn't signed by Apple)."
  echo "Later updates: Card Pull menu > Check for Updates…, or double-click 'Update Card Pull.command'."
  open "$APP"
  finish 0
else
  echo
  echo "The build failed. The full output is saved in:"
  echo "  $(pwd)/$LOG"
  echo "Send that file to Claude to get it fixed, then double-click this file again."
  open -R "$LOG"
  finish 1
fi
