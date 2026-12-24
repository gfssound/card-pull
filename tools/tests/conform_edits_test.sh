#!/bin/sh
# Conform with edited take info (Task 2 of the Edit Info plan). Run from the repo root after `make`.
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
size() { wc -c < "$1" | tr -d ' '; }
[ -d "$TX" ] && [ -d "$MIRROR" ] || { echo "SKIP: fixtures missing"; exit 0; }

REC=101_T1_111226_RELIANT003.WAV
mkdir -p "$T/rec" && cp "$MIRROR/$REC" "$T/rec/"
# The recorder file with its user bits set day-first: 12/11/26 instead of 11/12/26
python3 -I - "$T/rec/$REC" <<'PY'
import sys
p = sys.argv[1]; d = bytearray(open(p, 'rb').read())
head = bytes(d[:20000]).replace(b'11122600', b'12112600'); d[:20000] = head
open(p, 'wb').write(d)
PY
TREF=$(field "$T/rec/$REC" tref); SZ=$(size "$T/rec/$REC")
txrows() { python3 -I - "$1" <<'PY'
import csv, sys
rows = list(csv.DictReader(open(sys.argv[1])))
print(sum(1 for r in rows if r.get('Transmitter') and r.get('OutputFile')))
PY
}

# ---- conform_wav_ub_edit
$CP conform "$TX" -o "$T/o1" --mode add --recorder-dir "$T/rec" >/dev/null 2>&1
N1=$(txrows "$T/o1/ConformReport.csv" 2>/dev/null)
printf 'wav\t%s\t%s\t%s\tub=11122600\n' "$REC" "$SZ" "$TREF" > "$T/e1.tsv"
$CP conform "$TX" -o "$T/o2" --mode add --recorder-dir "$T/rec" --edits "$T/e1.tsv" >/dev/null 2>&1
N2=$(txrows "$T/o2/ConformReport.csv" 2>/dev/null)
if [ "$N1" = 0 ] && [ "${N2:-0}" -ge 1 ] && has "$(field "$T/o2/$REC" desc 2>/dev/null)" 'dUBITS=$11122600'; then ok conform_wav_ub_edit
else bad conform_wav_ub_edit "tx rows before=$N1 after=$N2"; fi

# ---- conform_wav_names
printf 'wav\t%s\t%s\t%s\tub=11122600\tscene=99\ttrk2=BOOM2\tcircled=1\n' "$REC" "$SZ" "$TREF" > "$T/e2.tsv"
$CP conform "$TX" -o "$T/o3" --mode add --recorder-dir "$T/rec" --edits "$T/e2.tsv" >/dev/null 2>&1
X=$(field "$T/o3/$REC" ixml 2>/dev/null); D=$(field "$T/o3/$REC" desc 2>/dev/null); e=""
has "$X" "<SCENE>99</SCENE>" || e="$e SCENE"; has "$D" "dSCENE=99" || e="$e dSCENE"
has "$X" "<NAME>BOOM2</NAME>" || e="$e NAME"; has "$X" "<CIRCLED>TRUE</CIRCLED>" || e="$e CIRCLED"
[ -z "$e" ] && ok conform_wav_names || bad conform_wav_names "missing:$e"

# ---- conform_tx_take_edit: every TX take moved to 01/01/25 -> nothing matches
cp "$MIRROR/$REC" "$T/rec/$REC"     # back to its real date
$CP keys "$TX" 2>/dev/null | awk -F'\t' '{ printf "take\t%s\tub=01012500\n", $0 }' > "$T/e3.tsv"
$CP conform "$TX" -o "$T/o4" --mode add --recorder-dir "$T/rec" >/dev/null 2>&1
$CP conform "$TX" -o "$T/o5" --mode add --recorder-dir "$T/rec" --edits "$T/e3.tsv" >/dev/null 2>&1
A=$(txrows "$T/o4/ConformReport.csv" 2>/dev/null); B=$(txrows "$T/o5/ConformReport.csv" 2>/dev/null)
[ "${A:-0}" -ge 1 ] && [ "$B" = 0 ] && ok conform_tx_take_edit || bad conform_tx_take_edit "tx rows unedited=$A edited=$B"

# ---- other_recorder_edit
mkdir -p "$T/other" && python3 -I tools/tests/make_other.py "$T/rec/$REC" "$T/other" >/dev/null
O=$T/other/R2_001.WAV
printf 'wav\tR2_001.WAV\t%s\t%s\ttrk1=CANTAR BOOM\n' "$(size "$O")" "$(field "$O" tref)" > "$T/e4.tsv"
$CP conform -o "$T/o6" --mode add --recorder-dir "$T/rec" --other "$T/other=Cantar" --edits "$T/e4.tsv" >/dev/null 2>&1
X=$(field "$T/o6/$REC" ixml 2>/dev/null)
has "$X" "<NAME>CANTAR BOOM</NAME>" && has "$X" "<NAME>Plant</NAME>" && ok other_recorder_edit || bad other_recorder_edit "track names: $(printf '%s' "$X" | grep -o '<NAME>[^<]*</NAME>' | tr '\n' ' ')"

rm -rf "$T"
echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
