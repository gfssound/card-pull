#!/bin/sh
# Prints the version number a build reports: the higher of VERSION (CI stamps it with the
# release's number) and the newest v* release tag this code is built on. So a build from
# source reports the same number as the release made from the same commit, without anyone
# committing a version bump.
cd "$(dirname "$0")/.." || exit 1
F=$(tr -d ' \r\n' < VERSION 2>/dev/null)
T=$(git describe --tags --match 'v[0-9]*' --abbrev=0 2>/dev/null | sed 's/^v//')
printf '%s\n%s\n' "$F" "$T" | awk -F. '
  /^[0-9]+(\.[0-9]+)*$/ { k = sprintf("%09d%09d%09d%09d", $1, $2, $3, $4); if (k > best) { best = k; v = $0 } }
  END { print (v == "" ? "0.0.0" : v) }'
