"""The Windows/Linux server keeps take edits (Task 5 of the Edit Info plan):
   python3 -I tools/tests/server_edits_test.py (after make desktop)."""
import json, os, shutil, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
from desk import Desk
CARD = os.environ.get('CP_TEST_CARD', '/home/claude/fakecard')
TX = os.environ.get('CP_TEST_TX', '/home/claude/fakecard_trx')
MIRROR = os.environ.get('CP_TEST_MIRROR', '/home/claude/manual-fixtures/mirror')
if not all(os.path.isdir(p) for p in (CARD, TX, MIRROR)): print('SKIP: fixtures missing'); sys.exit(0)
res = []
def check(name, cond, why=''):
    res.append(bool(cond)); print(('PASS ' if cond else 'FAIL ') + name + ('' if cond else ': ' + str(why)))
def rid(t): return f"{t['card']}:{t['index']}"
def find(d, t): return next(x for x in d.takes()['takes'] if x['card'] == t['card'] and x['index'] == t['index'])
def by_path(d, p): return next((x for x in d.takes()['takes'] if x.get('file') == p), None)

home = tempfile.mkdtemp(prefix='cphome'); T = tempfile.mkdtemp()
d = Desk([CARD, TX], home=home)
try:
    rec = [t for t in d.takes()['takes'] if not t.get('tx') and not t.get('imported')]
    a, b, c = rec[1], rec[2], rec[3]
    # edit_two_takes
    r = d.post('edits/set', id=[rid(a), rid(b)], scene='12A', ub='12112600')
    xa, xb = find(d, a), find(d, b)
    check('edit_two_takes', not r.get('error') and xa['scene'] == '12A' and xb['ub'] == '12112600'
          and set(xa.get('edited', [])) == {'scene', 'ub'} and xa.get('orig', {}).get('scene') == a['scene'], (r, xa))
    # only_changed_fields: a note edit leaves the scene edit alone
    d.post('edits/set', id=[rid(a)], note='wild')
    xa = find(d, a)
    check('only_changed_fields', xa['scene'] == '12A' and xa['note'] == 'wild' and set(xa['edited']) == {'scene', 'ub', 'note'}, xa)
    # clear_field: an empty scene is an edit, not "unchanged"
    d.post('edits/set', id=[rid(b)], scene='')
    check('clear_field', find(d, b)['scene'] == '' and 'scene' in find(d, b)['edited'], find(d, b))
    # track name and circled
    slot = int(a['names'][-1].split(':')[0])
    d.post('edits/set', **{'id': [rid(a)], f'trk{slot}': 'BOOMX', 'circled': '1'})
    xa = find(d, a)
    check('track_name_circled', any(n == f'{slot}:BOOMX' for n in xa['names']) and xa.get('circled') is True, xa)
    # restart: still there
    d.close(); d = Desk([CARD, TX], home=home)
    check('persist_restart', find(d, a)['scene'] == '12A' and find(d, b)['ub'] == '12112600', find(d, a))
    # revert
    d.post('edits/revert', id=[rid(b)])
    xb = find(d, b)
    check('revert', xb['scene'] == b['scene'] and xb['ub'] == b['ub'] and not xb.get('edited'), xb)
    # swap month and day, each take its own date
    d.post('edits/set', id=[rid(b)], ub='11122600'); d.post('edits/set', id=[rid(c)], ub='10122600')
    r = d.post('edits/set', id=[rid(b), rid(c)], swap='1')
    check('swap_each_take', not r.get('error') and find(d, b)['ub'] == '12112600' and find(d, c)['ub'] == '12102600', (r, find(d, b)['ub'], find(d, c)['ub']))
    # swap refused when one take can't swap; nothing changes
    d.post('edits/set', id=[rid(c)], ub='11252600')
    r = d.post('edits/set', id=[rid(b), rid(c)], swap='1')
    check('swap_refused', r.get('error') and r.get('take') == rid(c) and find(d, b)['ub'] == '12112600', (r, find(d, b)['ub']))
    # date: keeps each take's low byte
    d.post('edits/set', id=[rid(c)], ub='111226AB')
    d.post('edits/set', id=[rid(c)], date='12/24/26')
    check('date_keeps_low_byte', find(d, c)['ub'] == '122426AB', find(d, c)['ub'])
    # an edit whose key's timecode differs doesn't apply (another take with the same card label)
    d.close()
    ef = next(os.path.join(dp, f) for dp, _, fs in os.walk(home) for f in fs if f == 'edits.json')
    ed = json.load(open(ef))
    k = next(k for k in ed['takes'] if k.endswith(f"|{a['slot']}|" + k.split('|')[3] + '|' + k.split('|')[4]) and '12A' == ed['takes'][k].get('scene'))
    parts = k.split('|'); parts[3] = str(int(parts[3]) + 48000); k2 = '|'.join(parts)
    ed['takes'][k2] = ed['takes'].pop(k); json.dump(ed, open(ef, 'w'))
    d = Desk([CARD, TX], home=home)
    check('key_needs_same_timecode', find(d, a)['scene'] == a['scene'], find(d, a))
    # imported WAV: edit, remove, import the same file from another folder -> still edited
    os.makedirs(os.path.join(T, 'A')); os.makedirs(os.path.join(T, 'B'))
    src = os.path.join(MIRROR, '101_T1_111226_RELIANT003.WAV')
    pa = os.path.join(T, 'A', os.path.basename(src)); pb = os.path.join(T, 'B', os.path.basename(src))
    shutil.copy(src, pa); shutil.copy(src, pb)
    d.post('import', path=pa)
    w = by_path(d, pa)
    d.post('edits/set', id=[rid(w)], scene='77', circled='1')
    d.post('import/remove', path=pa); d.post('import', path=pb)
    wb = by_path(d, pb)
    check('wav_edit_follows_file', wb and wb['scene'] == '77' and wb.get('circled') is True and 'scene' in wb.get('edited', []), wb)
    # edits wait while a job reads the cards (no change under a running conform)
    d.post('conform', out=os.path.join(T, 'busy'), mode='add', recdir=MIRROR)
    r = d.post('edits/set', id=[rid(c)], scene='DURING')
    d.wait()
    check('no_edits_during_job', r.get('status') == 409 and find(d, c)['scene'] != 'DURING', r)
    # conform uses the imported WAV's edit (scene 77 in the output)
    out = os.path.join(T, 'out')
    d.post('conform', out=out, mode='add', recdir=os.path.join(T, 'B')); d.wait()
    of = os.path.join(out, 'Conformed', 'B', os.path.basename(src))
    info = json.loads(subprocess.run(['python3', '-I', 'tools/tests/wavcheck.py', 'info', of], capture_output=True, text=True).stdout or '{}')
    check('conform_uses_wav_edit', '<SCENE>77</SCENE>' in info.get('ixml', ''), info.get('ixml', '')[:200])
finally:
    d.close()
shutil.rmtree(T, ignore_errors=True); shutil.rmtree(home, ignore_errors=True)
print(f'{sum(res)} passed, {len(res) - sum(res)} failed')
sys.exit(0 if all(res) else 1)
