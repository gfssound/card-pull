"""Master folder layout (Task 4 of the Edit Info plan): python3 -I tools/tests/layout_test.py"""
import os, shutil, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
from desk import Desk
CARD = os.environ.get('CP_TEST_CARD', '/home/claude/fakecard')
TX = os.environ.get('CP_TEST_TX', '/home/claude/fakecard_trx')
MIRROR = os.environ.get('CP_TEST_MIRROR', '/home/claude/manual-fixtures/mirror')
if not all(os.path.isdir(p) for p in (CARD, TX, MIRROR)): print('SKIP: fixtures missing'); sys.exit(0)
res = []
def check(name, cond, why=''):
    res.append(cond); print(('PASS ' if cond else 'FAIL ') + name + ('' if cond else ': ' + why))

T = tempfile.mkdtemp(); M = os.path.join(T, 'Master')
os.makedirs(M)
d = Desk([CARD, TX])
try:
    tk = d.takes()['takes']
    rec = next(t for t in tk if not t.get('tx') and t.get('slot') == 2)     # a short recorder take
    ref = f"{rec['card']}:{rec['index']}" if 'index' in rec else rec['id']
    folder = rec['folderName']
    # convert
    d.post('convert', take=ref, out=M, report=1); d.wait()
    conv = os.path.join(M, 'Converted', folder)
    check('convert_into_converted', os.path.isdir(conv) and any(f.upper().endswith('.WAV') for f in os.listdir(conv)),
          str(os.listdir(M)))
    check('marker_file', os.path.isfile(os.path.join(M, '.cardpull-output')))
    # conform a recorder folder
    d.post('conform', out=M, mode='add', recdir=MIRROR); d.wait()
    cdir = os.path.join(M, 'Conformed', os.path.basename(MIRROR))
    check('conform_into_conformed', os.path.isfile(os.path.join(cdir, 'ConformReport.csv')), str(os.listdir(M)))
    check('no_old_style_folder', not any(n.endswith('_Conformed') for n in os.listdir(M)), str(os.listdir(M)))
    # two-step: recorder takes converted then conformed
    d.post('conform', take=ref, out=M, mode='add'); d.wait()
    cf = os.path.join(M, 'Conformed')
    check('two_step', os.path.isdir(os.path.join(cf, folder)), str(os.listdir(cf) if os.path.isdir(cf) else os.listdir(M)))
    # Find Cards must not offer a master folder (it holds Zaxcom WAVs) as a mirror card: make one
    # at the top of a "volume" under /mnt, where Find Cards looks.
    vol = '/mnt/cptest_master_vol'
    if os.access('/mnt', os.W_OK):
        shutil.rmtree(vol, ignore_errors=True)
        d.post('convert', take=ref, out=vol, report=0); d.wait()
        r = d.post('cards/find')
        check('find_cards_skips_master', os.path.isdir(os.path.join(vol, 'Converted')) and vol not in r.get('mirrors', []), str(r))
        shutil.rmtree(vol, ignore_errors=True)
    else: print('SKIP find_cards_skips_master (/mnt not writable)')
finally:
    d.close()
shutil.rmtree(T, ignore_errors=True)
print(f'{sum(res)} passed, {len(res) - sum(res)} failed')
sys.exit(0 if all(res) else 1)
