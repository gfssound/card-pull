#!/bin/sh
# The Sync view's "apply" (cardpull resync) on mono conforms, other recorders and edits
# (Task 6 of the Edit Info plan). Run after `make`.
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
[ -d "$TX" ] && [ -d "$MIRROR" ] || { echo "SKIP: fixtures missing"; exit 0; }
REC=101_T1_111226_RELIANT003.WAV; BASE=${REC%.WAV}
mkdir -p "$T/rec" && cp "$MIRROR/$REC" "$T/rec/"
unit() { python3 -I -c "import csv,sys; print(next(r['Transmitter'] for r in csv.DictReader(open(sys.argv[1])) if r.get('TransmitterTake')))" "$1"; }

# ---- resync_mono: the set is replaced, still mono, no poly file appears
$CP conform "$TX" -o "$T/m" --mode add --recorder-dir "$T/rec" --mono >/dev/null 2>&1
U=$(unit "$T/m/ConformReport.csv"); N0=$(ls "$T/m" | grep -c "^${BASE}_[0-9]*\.WAV$")
TXF=$(python3 -I -c "import csv,sys; print(next(r['OutputFile'] for r in csv.DictReader(open(sys.argv[1])) if r.get('TransmitterTake')))" "$T/m/ConformReport.csv")
cp "$T/m/$TXF" "$T/before.WAV"
$CP resync "$TX" --report "$T/m/ConformReport.csv" --file "$T/rec/$REC" --unit "$U" --latency 7 >/dev/null 2>&1
N1=$(ls "$T/m" | grep -c "^${BASE}_[0-9]*\.WAV$")
if [ "$N0" -ge 2 ] && [ "$N1" = "$N0" ] && [ ! -f "$T/m/$REC" ] && ! $W same-audio "$T/m/$TXF" "$T/before.WAV"; then ok resync_mono
else bad resync_mono "files $N0 -> $N1, poly $( [ -f "$T/m/$REC" ] && echo yes || echo no )"; fi

# ---- resync_keeps_other_recorder
mkdir -p "$T/other" && python3 -I tools/tests/make_other.py "$T/rec/$REC" "$T/other" >/dev/null
$CP conform "$TX" -o "$T/o" --mode add --recorder-dir "$T/rec" --other "$T/other=Cantar" >/dev/null 2>&1
C0=$(field "$T/o/$REC" channels); cp "$T/o/$REC" "$T/o_before.WAV"
$CP resync "$TX" --report "$T/o/ConformReport.csv" --file "$T/rec/$REC" --unit "$U" --latency 7 --other "$T/other=Cantar" >/dev/null 2>&1
C1=$(field "$T/o/$REC" channels); X=$(field "$T/o/$REC" ixml)
[ "$C1" = "$C0" ] && has "$X" "<NAME>Plant</NAME>" && ! $W same-audio "$T/o/$REC" "$T/o_before.WAV" && ok resync_keeps_other_recorder || bad resync_keeps_other_recorder "channels $C0 -> $C1 (or not conformed again)"

# ---- resync_keeps_edits
SZ=$(wc -c < "$T/rec/$REC" | tr -d ' '); TREF=$(field "$T/rec/$REC" tref)
printf 'wav\t%s\t%s\t%s\tscene=88\n' "$REC" "$SZ" "$TREF" > "$T/e.tsv"
$CP conform "$TX" -o "$T/e" --mode add --recorder-dir "$T/rec" --edits "$T/e.tsv" >/dev/null 2>&1
cp "$T/e/$REC" "$T/e_before.WAV"
$CP resync "$TX" --report "$T/e/ConformReport.csv" --file "$T/rec/$REC" --unit "$U" --latency 7 --edits "$T/e.tsv" >/dev/null 2>&1
has "$(field "$T/e/$REC" ixml)" "<SCENE>88</SCENE>" && ! $W same-audio "$T/e/$REC" "$T/e_before.WAV" && ok resync_keeps_edits || bad resync_keeps_edits "scene lost, or not conformed again"

rm -rf "$T"
echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
