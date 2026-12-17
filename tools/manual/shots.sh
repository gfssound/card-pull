#!/bin/sh
# Retakes the manual's screenshots (docs/manual/images) from the Windows/Linux window, so they
# match the current version. Run it whenever the window changes, and commit the images with
# the change. CI warns when the window has changed since the screenshots were taken.
#
#   sh tools/manual/shots.sh
#
# Needs: a Linux build environment (make desktop), Google Chrome, Node with Playwright, Python
# with Pillow, and the test material (too big for the repo), set by these variables:
#   CP_RECORDER_CARD   a Zaxcom recorder card (the Nov 12 day is the one pictured)
#   CP_TX_CARD         the matching transmitter card (LAV02)
#   CP_MIRROR_WAVS     a folder with the recorder's BWF copies of 101 / R1, 101 / 1, 101B / 3,
#                      101D / 3 and ROOM / 1, with RF dropouts cut into 101 / 1's BOOM and DAD
#                      (python3 tools/manual/make_dropouts.py <its copy of 101_T1_...WAV>)
#   CP_MIRROR_CARD     a mirror card with day folders (MIRROR128)
set -e
cd "$(dirname "$0")/../.."
REPO=$(pwd)
: "${CP_RECORDER_CARD:=/home/claude/fakecard}"
: "${CP_TX_CARD:=/home/claude/fakecard_trx}"
: "${CP_MIRROR_WAVS:=/home/claude/manual-fixtures/mirror}"
: "${CP_MIRROR_CARD:=/mnt/MIRROR128}"
for d in "$CP_RECORDER_CARD" "$CP_TX_CARD" "$CP_MIRROR_WAVS" "$CP_MIRROR_CARD"; do
    [ -d "$d" ] || { echo "missing test material: $d (see the top of this script)" >&2; exit 1; }
done

make desktop >/dev/null
SCRATCH=$(mktemp -d)
OUT="$SCRATCH/shots"; mkdir -p "$OUT"
# the home folder the pictures show (Save To, the folder browser)
SHOTS_HOME=${CP_SHOTS_HOME:-/tmp/card-pull}
rm -rf "$SHOTS_HOME"; mkdir -p "$SHOTS_HOME/Desktop" "$SHOTS_HOME/Documents" "$SHOTS_HOME/Music"
ln -s "$CP_MIRROR_WAVS" "$SHOTS_HOME/Desktop/mirror"          # shown as ~/Desktop/mirror
mkdir -p "$SHOTS_HOME/Desktop/CANTAR"                        # the Other Recorder picture's folder
cleanup() { [ -n "$PID" ] && kill "$PID" 2>/dev/null; rm -rf "$SCRATCH"; [ -n "$KEEP" ] || rm -rf "$SHOTS_HOME"; }
trap cleanup EXIT

HOME="$SHOTS_HOME" ./build/card-pull --no-window "$CP_RECORDER_CARD" "$CP_TX_CARD" > "$SCRATCH/url.txt" 2>&1 &
PID=$!
URL=
for i in $(seq 1 40); do sleep 0.5; URL=$(grep -m1 -o 'http://[^ ]*' "$SCRATCH/url.txt" || true); [ -n "$URL" ] && break; done
[ -n "$URL" ] || { cat "$SCRATCH/url.txt" >&2; echo "Card Pull didn't start" >&2; exit 1; }

HOME_FOR_SHOTS="$SHOTS_HOME" NODE_PATH=${NODE_PATH:-$(npm root -g)} node tools/manual/shots.js "$URL" "$OUT" "$SHOTS_HOME/Desktop/mirror" "$CP_MIRROR_CARD" "$SCRATCH"

# full-window pictures are saved 1600 pixels wide; the rest stay at 2x
python3 - "$OUT" <<'EOF'
import sys, glob, os
from PIL import Image
for f in glob.glob(os.path.join(sys.argv[1], '*.png')):
    im = Image.open(f)
    if im.width == 2640:
        im.resize((1600, round(im.height * 1600 / 2640)), Image.LANCZOS).save(f, optimize=True)
    else:
        im.save(f, optimize=True)
EOF
cp "$OUT"/*.png docs/manual/images/
sh tools/manual/stamp.sh > docs/manual/images/SCREENS
echo "Updated docs/manual/images ($(ls "$OUT" | wc -l) pictures) for $(sh tools/build_version.sh)."
