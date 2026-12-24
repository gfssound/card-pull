// Retakes the manual's screenshots from the Windows/Linux window (docs/manual/images).
// Run through tools/manual/shots.sh, which builds Card Pull, starts it with the test cards and
// passes: <url> <out dir> <mirror folder> <mirror card> <scratch dir>.
// Every picture is taken at 2x and saved at the size the manual uses.
const { chromium } = require('playwright');
const fs = require('fs');
const path = require('path');

const [URL, OUT, MIRROR, MIRROR_CARD, SCRATCH] = process.argv.slice(2);
const W = 1320, H = 860;                 // the window, in CSS pixels
const FULL = 1600;                        // full-window pictures are saved this wide

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

(async () => {
  const browser = await chromium.launch({ executablePath: process.env.CHROME || '/usr/bin/google-chrome' });
  const page = await browser.newPage({ viewport: { width: W, height: H }, deviceScaleFactor: 2 });
  const errors = [];
  page.on('pageerror', (e) => errors.push(e.message));
  await page.route('https://api.github.com/**', (r) => r.fulfill({ status: 404, json: {} }));   // no update pop-up

  const ev = (fn, arg) => page.evaluate(fn, arg);
  // wait for the job just started: first for it to be running (the status comes by polling), then for it to end
  const idle = async () => {
    for (let i = 0; i < 40 && !(await ev(() => S.job.running || S.jp.result !== null)); i++) await sleep(150);
    for (let i = 0; i < 600 && await ev(() => S.job.running); i++) await sleep(250);
  };
  const dropsDone = async () => { for (let i = 0; i < 600 && await ev(() => S.takes.some((t) => t.imported && t.dropState === 'checking')); i++) await sleep(250); };
  const closeModal = () => ev(() => { $('modal').innerHTML = ''; });
  const closeJob = () => ev(() => { S.jp.shown = false; renderJobPanel(); renderStatus(); });
  // save a picture: the whole window (scaled to FULL wide) or a clip (kept at 2x)
  const shot = async (name, clip) => {
    const file = path.join(OUT, name);
    if (clip) await page.screenshot({ path: file, clip });
    else await page.screenshot({ path: file });
    console.log('  ' + name);
  };
  const box = async (sel) => page.locator(sel).first().boundingBox();
  const sideRow = (text) => page.locator('#side .srow', { hasText: text }).first();

  await page.goto(URL);
  await sleep(1500);

  // ---- the session: dark, Date view, Nov 12, the mirror folder imported, four takes ticked
  await ev(async (o) => {
    setS('appearance', 'dark'); setS('groupBy', 'date'); setS('view', 'files'); setS('tab', 'convert');
    setS('output', o.out); setS('conformMode', 'add'); setS('recSource', 'selected'); setS('align', true);
    setS('postOn', true); setS('postProduction', 'Oticon Spot'); setS('postMixer', 'Ferris Shaheen');
    setS('postPhone', '917.324.8923'); setS('postEmail', 'ferris@gfssound.com');
    await api('import', { path: [o.mirror] }); await loadTakes(); renderAll();
  }, { out: path.join(process.env.HOME_FOR_SHOTS, 'Desktop', 'Card Pull Output'), mirror: MIRROR });
  await dropsDone();
  await sideRow('Nov 12').click(); await sleep(300);
  const pickTakes = (list) => ev((list) => {
    S.picked.clear();
    for (const [scene, take, imported] of list) {
      const t = visibleTakes().find((x) => x.scene === scene && String(x.take) === take && !x.tx && !!x.imported === imported);
      if (t) S.picked.add(t.id);
    }
    renderAll();
  }, list);
  await pickTakes([['101', 'R2', false], ['101', '1', false], ['101', '2', false], ['101', '3', false]]);
  await sleep(300);

  // 01: the window, its parts numbered
  await ev(() => {
    const r = (sel) => { const e = [...document.querySelectorAll(sel)].find((x) => x.offsetParent); return e ? e.getBoundingClientRect() : null; };
    const at = (n, x, y) => {
      const b = document.createElement('div');
      b.className = 'manual-mark'; b.textContent = n;
      b.style.cssText = `position:fixed;left:${x - 13}px;top:${y - 13}px;width:26px;height:26px;border-radius:13px;background:#e5534b;color:#fff;` +
        'font:700 14px Inter,system-ui,sans-serif;display:flex;align-items:center;justify-content:center;box-shadow:0 0 0 3px #fff;z-index:9999';
      document.body.appendChild(b);
    };
    const mid = (b) => b.top + b.height / 2;
    let b;
    if ((b = r('#viewseg'))) at(1, b.right + 20, mid(b));
    if ((b = r('[data-act=import]'))) at(2, b.left - 18, mid(b));
    if ((b = r('#groupseg'))) at(3, b.left + 22, mid(b));
    if ((b = r('[data-chg=filter]'))) at(4, b.right + 20, mid(b));
    if ((b = r('.cols'))) at(5, b.left + 14, mid(b));
    if ((b = r('#tabseg'))) at(6, b.left + 22, mid(b));
    const fld = document.querySelector('#foot .fld');                 // "Save To" is the field's own text
    if (fld && fld.firstChild && fld.firstChild.nodeType === 3) {
      const rg = document.createRange(); rg.selectNodeContents(fld.firstChild); b = rg.getBoundingClientRect();
      at(7, b.right + 20, mid(b));
    }
    const st = r('.status'), rs = r('#rescanBtn') || r('#sprog');
    if (st && rs) at(8, rs.right + 22, mid(st));
  });
  await shot('01-main-numbered.png');
  await ev(() => document.querySelectorAll('.manual-mark').forEach((e) => e.remove()));

  // 14: the same window in Daylight
  await ev(() => { setS('appearance', 'light'); renderChrome(); });
  await sleep(300);
  await shot('14-daylight.png');
  await ev(() => { setS('appearance', 'dark'); renderChrome(); });
  await sleep(300);

  // 03: the Date sidebar
  const side = await box('nav.side');
  await shot('03-sidebar-date.png', { x: side.x, y: side.y, width: side.width, height: Math.min(560, side.height) });

  // 04: the take list, scene 101 with LAV02 coverage
  const main = await box('main.files');
  await shot('04-list.png', { x: main.x, y: main.y, width: Math.min(790, main.width), height: 420 });

  // 05: the Convert panel, More Options open
  await ev(() => { document.querySelectorAll('#panel details').forEach((d) => { d.open = true; }); });
  await page.setViewportSize({ width: W, height: 1000 });
  await sleep(200);
  const panel = await box('aside.insp');
  await shot('05-convert-panel.png', { x: panel.x, y: panel.y, width: panel.width, height: panel.height });
  await ev(() => { document.querySelectorAll('#panel details').forEach((d) => { d.open = false; }); });
  await page.setViewportSize({ width: W, height: H });

  // 21: Edit Info for two takes (their take numbers differ: Take shows Mixed)
  await pickTakes([['101', 'R1', false], ['101', '1', false]]);
  await page.keyboard.press('Control+i'); await sleep(300);
  const ei = await box('#editinfo');
  if (ei) await shot('21-edit-info.png', { x: ei.x - 12, y: ei.y - 12, width: ei.width + 24, height: ei.height + 24 });
  await page.keyboard.press('Escape'); await sleep(150);

  // 17: imported files, two ticked, the Remove menu open
  await pickTakes([['101', 'R1', true], ['101', '1', true]]);
  await page.click('[data-act=removemenu]'); await sleep(250);
  await shot('17-list-imported.png', { x: main.x, y: main.y, width: Math.min(790, main.width), height: 560 });
  await page.keyboard.press('Escape'); await ev(() => { document.body.click(); });
  await sleep(150);

  // 07: the Conform panel after a run (recorder files: the mirror folder)
  await ev(async (o) => {
    setS('tab', 'conform'); setS('conformMode', 'add'); setS('recSource', 'folder'); setS('recFolder', o.mirror);
    renderChrome(); renderPanel(); renderFoot();
  }, { mirror: MIRROR });
  await page.click('[data-act=primary]');
  await idle(); await closeJob(); await closeModal();
  // 18: the progress window partway through that conform. The run takes a few seconds, too few
  // for its time estimate to show, so the window is drawn by the app's own code from a point
  // partway through it (a real line of the run's log as the latest file).
  // the conform's log line for one file, from its ConformReport (the page keeps only the last few log lines)
  let matchLine = '';
  try {
    const rep = fs.readFileSync(path.join(process.env.HOME_FOR_SHOTS, 'Desktop', 'Card Pull Output', path.basename(MIRROR) + '_Conformed', 'ConformReport.csv'), 'utf8').split('\n');
    const cols = rep[0].split(','), row = (rep.find((l) => l.startsWith('101D_')) || rep[1] || '').split(',');
    const v = (k) => (row[cols.indexOf(k)] || '').replace(/"/g, '');
    if (row.length > 5) matchLine = `00:00:00  ${v('RecorderFile')} ← ${v('Transmitter')} take ${v('TransmitterTake')}: matches ${v('MatchedTrack')}, latency ${v('LatencyStartMs')} → ${v('LatencyEndMs')} ms`;
  } catch (e) { console.log('  (no ConformReport for the progress picture: ' + e.message + ')'); }
  if (!matchLine) console.log('  (no match line for the progress picture)');
  await ev((line) => {
    const real = window.renderJobPanel;
    const keepLog = S.log.slice(), keepJob = S.job, keepJp = Object.assign({}, S.jp);
    if (line) S.log.push(line);
    S.jp = Object.assign({}, S.jp, { shown: true, hidden: false, result: null, problem: false, twoStep: false, stopping: false,
                                     title: 'Conforming with LAV02', started: Date.now() - 9000, ended: 0, output: S.set.output });
    S.job = { running: true, phase: 'Conforming', phaseFraction: 0.62, phaseElapsedMs: 9000, progress: 0.62, label: '' };
    real();
    window.renderJobPanel = () => {};
    window.__restoreJob = () => { window.renderJobPanel = real; S.log = keepLog; S.job = keepJob; S.jp = keepJp; S.jp.shown = false; real(); };
  }, matchLine);
  const jp = await box('#jobpanel .modal');
  if (jp) await shot('18-progress.png', { x: jp.x - 10, y: jp.y - 10, width: jp.width + 20, height: jp.height + 20 });
  await ev(() => window.__restoreJob());
  await ev(() => { setS('measuredOpen', true); S.measuredOpen = true; document.querySelectorAll('#panel details').forEach((d) => { d.open = false; }); renderPanel(); });
  await page.setViewportSize({ width: W, height: 1140 });
  await sleep(300);
  const panel2 = await box('aside.insp');
  await shot('07-conform-panel.png', { x: panel2.x, y: panel2.y, width: panel2.width, height: panel2.height });

  // 19: the Post Report configurator
  await page.click('[data-act=postcfg]'); await sleep(300);
  const pr = await box('#modal .modal');
  await shot('19-post-report.png', { x: pr.x - 12, y: pr.y - 12, width: pr.width + 24, height: pr.height + 24 });
  await closeModal(); await ev(() => renderPanel());
  await page.setViewportSize({ width: W, height: H });

  // 08: Replace a Track
  await ev(() => { setS('conformMode', 'replace'); setS('measuredOpen', false); renderPanel(); });
  await sleep(250);
  const panel3 = await box('aside.insp');
  await shot('08-replace.png', { x: panel3.x, y: panel3.y, width: panel3.width, height: 560 });
  await ev(() => { setS('conformMode', 'add'); renderPanel(); });

  // 20: Other Recorder, with a second recorder's folder added
  await page.setViewportSize({ width: W, height: 1140 });
  await ev((d) => { setS('otherDirs', [d]); renderPanel(); renderFoot(); }, path.join(process.env.HOME_FOR_SHOTS, 'Desktop', 'CANTAR'));
  await sleep(300);
  {
    const rf = await page.locator('#panel .fld', { hasText: 'Recorder Files' }).first().boundingBox();
    const of = await page.locator('#panel .fld', { hasText: 'Other Recorder' }).first().boundingBox();
    const pb = await box('aside.insp');
    if (rf && of) await shot('20-other-recorder.png', { x: pb.x, y: rf.y - 12, width: pb.width, height: of.y + of.height - rf.y + 24 });
  }
  await ev(() => { setS('otherDirs', []); renderPanel(); renderFoot(); });
  await page.setViewportSize({ width: W, height: H });

  // 09 / 10 / 11: the Sync view on 101D / 3
  await ev(() => { setS('view', 'sync'); renderAll(); });
  await sleep(500);
  await page.locator('[data-act=syncrow]', { hasText: '101D' }).first().click();
  for (let i = 0; i < 40 && !(await ev(() => !!(S.sync.ex && S.sync.ex.rec))); i++) await sleep(250);
  await ev(() => { syncAction('before', '1'); syncAction('stacked', '0'); syncAction('zoom', '75'); });
  await sleep(500);
  await shot('09-sync-before.png');
  await page.setViewportSize({ width: W, height: 949 });
  await ev(() => syncAction('snap'));
  await sleep(500);
  await shot('10-sync-nudged.png');
  await ev(() => { syncAction('reset'); syncAction('before', '0'); syncAction('stacked', '1'); });
  await sleep(700);
  await shot('11-sync-after.png');
  await page.setViewportSize({ width: W, height: H });

  // 15: Playback, 101 / 1 with BOOM soloed
  await ev(async () => {
    setS('view', 'play'); renderAll();
    const t = S.takes.find((x) => x.imported && x.scene === '101' && String(x.take) === '1');
    await playLoad(t.id);
  });
  await sleep(1200);
  await ev(() => {
    let boom = 0;
    for (let c = 0; c < 32; c++) if (/BOOM/i.test(playName(c) || '')) { boom = c; break; }
    P.solo.add(boom); applyGains(); renderPlayTracks(); playSeek(12);
  });
  await sleep(600);
  await shot('15-playback.png');
  await ev(() => { try { playStop(true); } catch (e) { /* not playing */ } setS('view', 'files'); renderAll(); });

  // 16: the RF dropout report
  await ev(() => dropReport()); await sleep(300);
  const dr = await box('#modal .modal');
  if (dr) await shot('16-dropouts.png', { x: dr.x - 12, y: dr.y - 12, width: dr.width + 24, height: dr.height + 24 });
  await closeModal();

  // 12: the folder browser
  await page.click('[data-act=output]'); await sleep(600);
  await shot('12-folder-browser.png');
  await closeModal();

  // 06: Card & Folder view with the mirror card open
  await ev(async (o) => { await api('import', { path: [o.card] }); await loadTakes(); setS('groupBy', 'card'); S.sel = null; renderAll(); }, { card: MIRROR_CARD });
  await dropsDone();
  await page.locator('#side [data-act=root]', { hasText: path.basename(MIRROR_CARD) }).click(); await sleep(500);
  await shot('06-card-view.png', { x: 0, y: 0, width: W, height: 420 });

  console.log(errors.length ? 'page errors: ' + errors.join('; ') : 'no page errors');
  await browser.close();
  void FULL;
})().catch((e) => { console.error(e); process.exit(1); });
