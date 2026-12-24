// Edit Info and mono conforms in the Windows/Linux window (Task 6 of the Edit Info plan).
// NODE_PATH=$(npm root -g) node tools/tests/editinfo_ui.js   (after make desktop)
const { chromium } = require('playwright');
const { spawn } = require('child_process');
const fs = require('fs'), os = require('os'), path = require('path');
const CARD = process.env.CP_TEST_CARD || '/home/claude/fakecard', TX = process.env.CP_TEST_TX || '/home/claude/fakecard_trx';
const MIRROR = process.env.CP_TEST_MIRROR || '/home/claude/manual-fixtures/mirror';
let pass = 0, fail = 0;
const check = (n, c, why) => { if (c) { pass++; console.log('PASS ' + n); } else { fail++; console.log('FAIL ' + n + ': ' + JSON.stringify(why)); } };
(async () => {
  const home = fs.mkdtempSync(path.join(os.tmpdir(), 'cphome')); fs.mkdirSync(path.join(home, 'Desktop'));
  const out = fs.mkdtempSync(path.join(os.tmpdir(), 'cpout'));
  const srv = spawn('./build/card-pull', ['--no-window', CARD, TX], { env: { ...process.env, HOME: home, XDG_CONFIG_HOME: path.join(home, '.config') } });
  const url = await new Promise((res) => srv.stdout.once('data', (d) => res(String(d).split('\n')[0].trim())));
  const b = await chromium.launch({ executablePath: '/usr/bin/google-chrome' });
  const p = await b.newPage({ viewport: { width: 1400, height: 900 } });
  await p.route('https://api.github.com/**', (r) => r.fulfill({ status: 404, json: {} }));
  const errors = []; p.on('pageerror', (e) => errors.push(String(e)));
  try {
    await p.goto(url); await p.waitForFunction(() => typeof S !== 'undefined' && S.takes && S.takes.length > 3);
    const ev = (f, a) => p.evaluate(f, a);
    const ids = await ev(() => { const r = S.takes.filter((t) => !t.tx && !t.imported); const a = r[1], c = r.find((t) => t.scene !== a.scene && t.id !== a.id); return [a.id, c.id]; });
    const take = (id) => ev((i) => { const t = S.byId.get(i); return { scene: t.scene, note: t.note, ub: t.ub, circled: t.circled, edited: t.edited || [], dayCode: t.dayCode }; }, id);
    const before = [await take(ids[0]), await take(ids[1])];
    await ev((x) => { S.sel = 'card|' + S.byId.get(x[0]).card; S.picked = new Set(x); renderSide(); renderMain(); }, ids);
    // open with the shortcut: mixed scene shows as an empty field with "Mixed"
    await p.keyboard.press('Control+i');
    await p.waitForSelector('#editinfo', { timeout: 3000 }).catch(() => {});
    const scene = await p.$('#editinfo [data-ei=scene]');
    check('open_with_shortcut_mixed', scene && (await scene.inputValue()) === '' && (await scene.getAttribute('placeholder')) === 'Mixed', scene ? await scene.getAttribute('placeholder') : 'no Edit Info');
    const circ = await p.$('#editinfo [data-ei=circled]');
    check('circled_mixed_state', circ && await circ.evaluate((e) => e.indeterminate || e.checked === false), 'no circled box');
    // change only the note
    if (scene) {
      await p.fill('#editinfo [data-ei=note]', 'N1');
      await p.click('#editinfo [data-eia=ok]');
      await p.waitForFunction((i) => S.byId.get(i) && S.byId.get(i).note === 'N1', ids[1], { timeout: 5000 }).catch(() => {});
    }
    const after = [await take(ids[0]), await take(ids[1])];
    check('only_note_changed', after[0].note === 'N1' && after[1].note === 'N1' && after[0].scene === before[0].scene && after[1].scene === before[1].scene, after);
    // swap month and day over two takes on different days: each keeps its own date
    await ev(async (x) => { await api('edits/set', { id: [x[0]], ub: '11122600' }); await api('edits/set', { id: [x[1]], ub: '10122600' }); await loadTakes(); S.picked = new Set(x); renderMain(); }, ids);
    await p.keyboard.press('Control+i');
    await p.click('#editinfo [data-eia=swap]', { timeout: 3000 }).catch(() => {});
    await p.click('#editinfo [data-eia=ok]', { timeout: 3000 }).catch(() => {});
    await p.waitForFunction((i) => S.byId.get(i).ub === '12112600', ids[0], { timeout: 5000 }).catch(() => {});
    const sw = [await take(ids[0]), await take(ids[1])];
    const show = (id) => ev((i) => { S.sel = 'date|' + S.byId.get(i).dayKey; renderSide(); renderMain(); }, id);
    await show(ids[0]);
    check('edited_marker', !!(await p.$(`.row[data-id="${ids[0]}"] .edot`)), 'no .edot on the edited user bits');
    check('swap_keeps_each_date', sw[0].ub === '12112600' && sw[1].ub === '12102600' && sw[0].dayCode === '121126', sw);
    // date field: the take moves to that day
    await ev((x) => { S.picked = new Set([x[0]]); renderMain(); }, ids);
    await p.keyboard.press('Control+i');
    await p.fill('#editinfo [data-ei=date]', '12/24/26', { timeout: 3000 }).catch(() => {});
    await p.click('#editinfo [data-eia=ok]', { timeout: 3000 }).catch(() => {});
    await p.waitForFunction((i) => S.byId.get(i).dayCode === '122426', ids[0], { timeout: 5000 }).catch(() => {});
    check('date_moves_take', (await take(ids[0])).dayCode === '122426', await take(ids[0]));
    // revert from the row's right-click menu
    await show(ids[0]);
    await p.click(`.row[data-id="${ids[0]}"]`, { button: 'right', timeout: 5000 }).catch(() => {});
    await p.click('#rmenu [data-act=revertinfo]', { timeout: 3000 }).catch(() => {});
    await p.waitForFunction((i) => !(S.byId.get(i).edited || []).length, ids[0], { timeout: 5000 }).catch(() => {});
    const rv = await take(ids[0]);
    check('revert_from_menu', rv.note === before[0].note && rv.ub === before[0].ub && !rv.edited.length, rv);
    // conform panel: File Type Mono writes one file per track, and the Sync view opens it
    await ev(async (a) => { setS('output', a.out); setS('tab', 'conform'); setS('conformMode', 'add'); setS('recSource', 'folder'); setS('recFolder', a.m); renderPanel(); renderFoot(); }, { out, m: MIRROR });
    const monoBtn = await p.$('[data-act=setseg][data-k=conformLayout][data-v=mono]');
    check('conform_file_type_control', !!monoBtn, 'no conformLayout control');
    await ev(() => { setS('conformLayout', 'mono'); renderPanel(); });
    await p.click('[data-act=primary]');
    await p.waitForFunction(() => S.job && S.job.running, null, { timeout: 10000 }).catch(() => {});
    await p.waitForFunction(() => S.job && !S.job.running, null, { timeout: 600000 }).catch(() => {});
    const cdir = path.join(out, 'Conformed', path.basename(MIRROR));
    const monos = fs.existsSync(cdir) ? fs.readdirSync(cdir).filter((f) => /_\d+\.WAV$/.test(f)) : [];
    check('mono_conform_from_window', monos.length >= 6, fs.existsSync(cdir) ? fs.readdirSync(cdir).slice(0, 5) : 'no folder');
    await ev(() => { setS('view', 'sync'); renderAll(); });
    await p.waitForFunction(() => S.sync.rows && S.sync.rows.length, null, { timeout: 15000 }).catch(() => {});
    const syncOk = await ev(async () => {
      const r = (S.sync.rows || []).find((x) => x.outputPath.match(/_\d+\.WAV$/)) || S.sync.rows[0]; if (!r) return 'no rows';
      try { const m = await api('sync/load', { rec: r.recorderPath, track: r.track, conf: r.outputPath, unit: r.unit, take: r.take, center: -1 }); return m.hasConf ? 'ok' : 'no conformed track'; }
      catch (e) { return e.message; }
    });
    check('sync_opens_mono_conform', syncOk === 'ok', syncOk);
    check('no_page_errors', !errors.length, errors);
  } finally {
    await b.close(); srv.kill();
    fs.rmSync(out, { recursive: true, force: true }); fs.rmSync(home, { recursive: true, force: true });
  }
  console.log(`${pass} passed, ${fail} failed`);
  process.exit(fail ? 1 : 0);
})();
