#!/bin/sh
# Tests for editing take info (Task 1 and 2 of the Edit Info plan). Run from the repo root
# after `make`. Fixtures (not in the repo): CP_TEST_CARD (a recorder card),
# CP_TEST_TX (a transmitter card), CP_TEST_MIRROR (a folder of the recorder's WAVs).
CARD=${CP_TEST_CARD:-/home/claude/fakecard}
TX=${CP_TEST_TX:-/home/claude/fakecard_trx}
MIRROR=${CP_TEST_MIRROR:-/home/claude/manual-fixtures/mirror}
CP=${CP_BIN:-./cardpull}
W="python3 -I tools/tests/wavcheck.py"
T=$(mktemp -d)
pass=0; fail=0
ok() { pass=$((pass + 1)); echo "PASS $1"; }
bad() { fail=$((fail + 1)); echo "FAIL $1: $2"; }
field() { $W info "$1" | python3 -I -c "import json,sys; print(json.load(sys.stdin)['$2'])"; }
has() { case "$1" in *"$2"*) return 0;; esac; return 1; }
[ -d "$CARD" ] || { echo "SKIP: no recorder card at $CARD"; exit 0; }

# The key line of take 2 on the card (label, folder, slot, tc, samples)
KEY=$($CP keys "$CARD" 2>/dev/null | awk -F'\t' '$3 == 2 { print; exit }')
[ -n "$KEY" ] || { bad keys "cardpull keys printed nothing for take 2"; }

FOLDER=$(printf '%s' "$KEY" | awk -F'\t' '{print $2}')

# ---- plain convert for comparison
$CP convert "$CARD" --folder "$FOLDER" --take 2 -o "$T/plain" --no-report >/dev/null 2>&1
PLAIN=$(ls "$T/plain/$FOLDER/"*.WAV 2>/dev/null | head -1)

# ---- convert_edit_fields
printf 'take\t%s\tscene=12A\ttake=3\tnote=wild\tcircled=1\tub=12112600\ttrk3=Boom\n' "$KEY" > "$T/e1.tsv"
$CP convert "$CARD" --folder "$FOLDER" --take 2 -o "$T/e1" --no-report --edits "$T/e1.tsv" >/dev/null 2>&1
F=$(ls "$T/e1/$FOLDER/"*.WAV 2>/dev/null | head -1)
if [ -z "$F" ]; then bad convert_edit_fields "no file written"; else
  D=$(field "$F" desc); X=$(field "$F" ixml); e=""
  has "$D" "dSCENE=12A" || e="$e dSCENE"; has "$D" "dTAKE=3" || e="$e dTAKE"; has "$D" "dNOTE=wild" || e="$e dNOTE"
  has "$D" 'dUBITS=$12112600' || e="$e dUBITS"; has "$D" "dTRK2=Boom" || e="$e dTRK2"
  has "$X" "<SCENE>12A</SCENE>" || e="$e SCENE"; has "$X" "<TAKE>3</TAKE>" || e="$e TAKE"
  has "$X" "<CIRCLED>TRUE</CIRCLED>" || e="$e CIRCLED"; has "$X" "<NAME>Boom</NAME>" || e="$e NAME"
  $W same-audio "$F" "$PLAIN" || e="$e audio-changed"
  [ -z "$e" ] && ok convert_edit_fields || bad convert_edit_fields "missing:$e"
fi

# ---- convert_clear_scene
printf 'take\t%s\tscene=\n' "$KEY" > "$T/e2.tsv"
$CP convert "$CARD" --folder "$FOLDER" --take 2 -o "$T/e2" --no-report --scene-names --edits "$T/e2.tsv" >/dev/null 2>&1
F=$(ls "$T/e2/$FOLDER/"*.WAV 2>/dev/null | head -1)
if [ -z "$F" ]; then bad convert_clear_scene "no file written"; else
  D=$(field "$F" desc); X=$(field "$F" ixml); e=""
  has "$D" "dSCENE=" && e="$e dSCENE-present"; has "$X" "<SCENE>" && e="$e SCENE-present"
  case "$(basename "$F")" in *_T*) e="$e named-by-scene";; esac
  [ -z "$e" ] && ok convert_clear_scene || bad convert_clear_scene "$e ($(basename "$F"))"
fi

# ---- convert_name_sanitize
printf 'take\t%s\tscene=1/2\ttake=a:b\n' "$KEY" > "$T/e3.tsv"
$CP convert "$CARD" --folder "$FOLDER" --take 2 -o "$T/e3" --no-report --scene-names --edits "$T/e3.tsv" >/dev/null 2>&1
N=$(ls "$T/e3/$FOLDER/" 2>/dev/null | grep -i '\.wav$' | head -1)
case "$N" in "1-2_Ta-b_${FOLDER}002.WAV") ok convert_name_sanitize;; *) bad convert_name_sanitize "got '$N'";; esac

# ---- sound_report_circled
printf 'take\t%s\tcircled=1\n' "$KEY" > "$T/e4.tsv"
$CP convert "$CARD" --folder "$FOLDER" --take 2 -o "$T/e4" --edits "$T/e4.tsv" >/dev/null 2>&1
R=$(ls "$T/e4/$FOLDER/"SoundReport*.csv 2>/dev/null | head -1)
if [ -z "$R" ]; then bad sound_report_circled "no sound report"; else
  python3 -I - "$R" <<'PY' && ok sound_report_circled || bad sound_report_circled "no Circled column with Y"
import csv, sys
rows = list(csv.reader(open(sys.argv[1], encoding='utf-8', errors='replace')))
hdr = next((i for i, r in enumerate(rows) if 'Circled' in r), None)
if hdr is None: sys.exit(1)
c = rows[hdr].index('Circled')
sys.exit(0 if any(len(r) > c and r[c] == 'Y' for r in rows[hdr + 1:]) else 1)
PY
fi

# ---- swap_month_day
S=$($CP ub-swap 11122600 2>/dev/null); [ "$S" = "12112600" ] && ok swap_month_day || bad swap_month_day "11122600 -> '$S'"
$CP ub-swap 11252600 >/dev/null 2>&1; [ $? -eq 1 ] && ok swap_month_day_invalid || bad swap_month_day_invalid "11252600 (day 25 as a month) accepted"

[ "${CP_TEST_PART:-1}" = 2 ] && . tools/tests/edits_conform_part.sh

rm -rf "$T"
echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
