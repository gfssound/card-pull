#!/bin/sh
# Stamp a version number into everything that shows one:
#   tools/set_version.sh 0.1.5
# CI runs this before building each release (the number comes from the workflow's version
# job); run it by hand to change the version of a local build.
set -e
V="$1"
case "$V" in ''|*[!0-9.]*|.*|*.|*..*) echo "usage: $0 MAJOR.MINOR.PATCH" >&2; exit 1 ;; esac
cd "$(dirname "$0")/.."
IFS=. read -r A B C D <<EOT
$V
EOT
printf '%s\n' "$V" > VERSION
cat > Sources/CardPullCore/include/cp_version.h <<EOT
/* Card Pull's version. CI rewrites this file (tools/set_version.sh) with each release's
   number before building; the committed value is what a local build reports. */
#ifndef CP_VERSION_H
#define CP_VERSION_H
#define CP_VERSION    "$V"
#define CP_VERSION_RC ${A:-0},${B:-0},${C:-0},${D:-0}
#endif
EOT
# Mac: the string after CFBundleShortVersionString
awk -v v="$V" '{ if (k) { sub(/<string>[^<]*<\/string>/, "<string>" v "</string>"); k = 0 } if ($0 ~ /CFBundleShortVersionString/) k = 1; print }' \
  Resources/Info.plist > Resources/Info.plist.tmp && mv Resources/Info.plist.tmp Resources/Info.plist
# Windows: the manifest's four-part version
sed "s/name=\"CardPull\" version=\"[0-9.]*\"/name=\"CardPull\" version=\"${A:-0}.${B:-0}.${C:-0}.${D:-0}\"/" \
  Resources/windows/cardpull.manifest > Resources/windows/cardpull.manifest.tmp && mv Resources/windows/cardpull.manifest.tmp Resources/windows/cardpull.manifest
echo "Card Pull $V"
