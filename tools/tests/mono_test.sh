#!/bin/sh
# Mono (one file per track) conform output (Task 3 of the Edit Info plan). Run after `make`.
TX=${CP_TEST_TX:-/home/claude/fakecard_trx}
MIRROR=${CP_TEST_MIRROR:-/home/claude/manual-fixtures/mirror}
CP=${CP_BIN:-./cardpull}
W="python3 -I tools/tests/wavcheck.py"
T=$(mktemp -d)
pass=0; fail=0
ok() { pass=$((pass + 1)); echo "PASS $1"; }
bad() { fail=$((fail + 1)); echo "FAIL $1: $2"; }
[ -d "$TX" ] && [ -d "$MIRROR" ] || { echo "SKIP: fixtures missing"; exit 0; }
REC=101_T1_111226_RELIANT003.WAV; BASE=${REC%.WAV}

$CP conform "$TX" -o "$T/poly" --mode add --recorder-dir "$MIRROR" --file "$REC" >/dev/null 2>&1
$CP conform "$TX" -o "$T/mono" --mode add --recorder-dir "$MIRROR" --file "$REC" --mono >/dev/null 2>&1

# ---- mono_files_match_poly: N files, one channel each, file k = poly channel k, same time reference
python3 -I - "$T/poly/$REC" "$T/mono" "$BASE" <<'PY' && ok mono_files_match_poly || bad mono_files_match_poly "see above"
import os, sys, subprocess, json
poly, d, base = sys.argv[1:]
w = lambda *a: subprocess.run(['python3', '-I', 'tools/tests/wavcheck.py', *a], capture_output=True, text=True)
pi = json.loads(w('info', poly).stdout); n = pi['channels']
files = sorted(f for f in os.listdir(d) if f.startswith(base + '_') and f.endswith('.WAV'))
want = [f'{base}_{k}.WAV' for k in range(1, n + 1)]
if files != want: print('files', files, 'want', want); sys.exit(1)
fam = set()
for k, f in enumerate(want, 1):
    p = os.path.join(d, f); i = json.loads(w('info', p).stdout); x = i['ixml']
    if i['channels'] != 1: print(f, 'channels', i['channels']); sys.exit(1)
    if i['tref'] != pi['tref']: print(f, 'tref'); sys.exit(1)
    if w('same-channel', p, poly, str(k)).returncode: print(f, 'audio differs from poly channel', k); sys.exit(1)
    import re
    g = lambda t: (re.search(f'<{t}>([^<]*)</{t}>', x) or [None, None])[1]
    if g('TRACK_COUNT') != '1' or g('CHANNEL_INDEX') != str(k) or g('INTERLEAVE_INDEX') != '1':
        print(f, 'track list', g('TRACK_COUNT'), g('CHANNEL_INDEX'), g('INTERLEAVE_INDEX')); sys.exit(1)
    pn = re.findall('<NAME>([^<]*)</NAME>', pi['ixml'])[k - 1]
    if g('NAME') != pn: print(f, 'name', g('NAME'), 'want', pn); sys.exit(1)
    if g('TOTAL_FILES') != str(n) or g('FILE_SET_INDEX') != str(k): print(f, 'file set', g('TOTAL_FILES'), g('FILE_SET_INDEX')); sys.exit(1)
    fam.add(g('FAMILY_UID'))
src = re.search('<FAMILY_UID>([^<]*)</FAMILY_UID>', pi['ixml'])
if len(fam) != 1 or (src and src.group(1) in fam): print('family uid', fam); sys.exit(1)
PY

# ---- mono_report: the TX row points at the file holding the TX track; OutputFiles lists the set
python3 -I - "$T/mono" "$BASE" <<'PY' && ok mono_report || bad mono_report "see above"
import csv, os, re, sys
d, base = sys.argv[1:]
rows = [r for r in csv.DictReader(open(os.path.join(d, 'ConformReport.csv'))) if r.get('Transmitter')]
if not rows: print('no TX row'); sys.exit(1)
r = rows[0]
x = open(os.path.join(d, r['OutputFile']), 'rb').read(20000).decode('latin1')
if '<NAME>TX ' not in x: print('OutputFile', r['OutputFile'], 'is not the TX track'); sys.exit(1)
files = r.get('OutputFiles', '').split(';')
if len(files) < 2 or not all(f.startswith(base + '_') for f in files): print('OutputFiles', files); sys.exit(1)
PY

# ---- mono_post_report: one row for the recorder file, named after the set's first file
mkdir -p "$T/post" && $CP postreport "$T/mono" -o "$T/post" >/dev/null 2>&1
python3 -I - "$T/post" "$BASE" <<'PY' && ok mono_post_report || bad mono_post_report "see above"
import csv, glob, os, sys
d, base = sys.argv[1:]
f = (glob.glob(os.path.join(d, '*.csv')) or [None])[0]
if not f: print('no post report csv'); sys.exit(1)
rows = list(csv.reader(open(f, encoding='utf-8', errors='replace')))
hit = [r for r in rows if any(c.startswith(base) for c in r)]
names = sorted({c for r in hit for c in r if c.startswith(base + '_') and c.endswith('.WAV')})
if len(hit) != 1 or names != [base + '_1.WAV']: print('rows', len(hit), names); sys.exit(1)
PY

# ---- mono_tx_only_names / mono_merge_names
$CP conform "$TX" -o "$T/txo" --mode tx-only --recorder-dir "$MIRROR" --file "$REC" --mono >/dev/null 2>&1
[ -f "$T/txo/${BASE}_TX_1.WAV" ] && ok mono_tx_only_names || bad mono_tx_only_names "$(ls "$T/txo" | tr '\n' ' ')"
if [ -n "$CP_TEST_SLOW" ]; then     # a day of merged transmitters: ~1 min and ~3 GB
  $CP conform "$TX" -o "$T/mrg" --mode merge --mono --date 111226 >/dev/null 2>&1
  N=$(ls "$T/mrg" | grep -c '_TX_[0-9]*\.WAV$'); P=$(ls "$T/mrg" | grep -c '_TX\.WAV$')
  [ "$N" -ge 1 ] && [ "$P" = 0 ] && ok mono_merge_names || bad mono_merge_names "mono $N, poly $P: $(ls "$T/mrg" | head -3 | tr '\n' ' ')"
  rm -rf "$T/mrg"
else echo "SKIP mono_merge_names (set CP_TEST_SLOW=1)"; fi

rm -rf "$T"
echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
