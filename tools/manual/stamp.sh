#!/bin/sh
# A fingerprint of the Windows/Linux window the manual's screenshots are taken from.
# docs/manual/images/SCREENS holds the fingerprint of the window they show; CI compares the two
# and warns when the window has changed since (retake them with tools/manual/shots.sh).
cd "$(dirname "$0")/../.."
if command -v sha256sum >/dev/null; then sha256sum Sources/desktop/ui.html | cut -c1-16
else shasum -a 256 Sources/desktop/ui.html | cut -c1-16; fi
