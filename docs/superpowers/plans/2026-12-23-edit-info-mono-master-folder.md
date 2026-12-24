# Edit Info, Mono Conforms and Master Folder Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let users correct take info (scene, take, note, circled, date, track names) inside Card Pull, write conforms as one file per track, and keep all output under one master folder with Converted/Conformed subfolders.

**Architecture:** The C core gets an edit API that changes the in-memory takes of an open card (so convert, reports and conform all see the edits) plus a key-matched edit list for WAV files in conform; conform's renderer gains a mono writer. Both apps keep edits in an `edits.json` in their settings folder, re-apply them when cards/imports load, and lay out output under the master folder.

**Tech Stack:** C11 core and CLI (`make`), C HTTP server + single-file `ui.html` (Windows/Linux), SwiftUI (Mac, CI-only compile), Playwright for window tests, Python for file checks.

**Spec:** `docs/superpowers/specs/2026-12-23-edit-info-mono-master-folder-design.md`

## Global Constraints

- Cards are never written to. Edits live in Card Pull (`edits.json`).
- Field limits (from `cp_take`): scene 16, take 8, note 32, track name 32 characters.
- Date edits change user bits' top three bytes (MMDDYY) and keep the low byte; no user bits → `MMDDYY00`.
- Take key: card label + folder name + slot + start TC (samples) + samples. WAV key: file name + size + BWF time reference.
- Mono names: `<poly name without .WAV>_<n>.WAV`; FILE_SET TOTAL_FILES = tracks, FILE_SET_INDEX, one new shared FAMILY_UID.
- Layout: `<master>/Converted/<card folder>/`, `<master>/Conformed/<folder>/`, `<master>/Conformed/Merged_<date>/`; marker file `.cardpull-output` in `<master>`.
- Audio samples are never altered by any of this.
- Every `ui.html` change: `make desktop` before testing; retake screenshots (`sh tools/manual/shots.sh`) and update the prototype before release (CLAUDE.md).

## Review Focus

- A card whose takes span several days: Swap Month and Day must keep each take's own date (Task 6 test).
- Two cards with the same label (re-formatted card): an edit must not land on a take whose TC or length differs (Task 5 test).
- A field the user clears on purpose (empty Scene) must be written as empty, not treated as "unchanged" (Task 1 test).
- Edited scene/take containing `/ \ : * ? " < > |` with Name Files by Scene & Take on: file names must be sanitized (Task 1 test).
- Mono Merge (`…_TX.WAV`) and Transmitters Only outputs get `_TX_<n>.WAV`, and the Sync view still opens a mono conform's transmitter track (Task 3 and Task 6 tests).

---

### Task 1: Core edit API for card takes, CLI `--edits`

**Files:**
- Modify: `Sources/CardPullCore/include/cardpull.h`, `Sources/CardPullCore/cardpull.c` (take edits, CIRCLED in iXML/bext, Circled column in the sound report, file-name sanitizing), `Sources/cardpull/main.c` (`--edits FILE` for `convert` and `conform`)
- Create: `tools/tests/edits_test.sh`, `tools/tests/wavcheck.py` (reads bext description, iXML fields, channel count, sample equality between files)

**Interfaces:**
- Produces:
  - `uint8_t circled;` in `cp_take` (0 from cards).
  - `enum { CP_EDIT_SCENE = 1, CP_EDIT_TAKE = 2, CP_EDIT_NOTE = 4, CP_EDIT_CIRCLED = 8, CP_EDIT_UB = 16 };`
  - `typedef struct { unsigned set; char scene[17], take[9], note[33]; int circled; uint32_t userbits; char track_names[CP_MAX_TRACKS][33]; uint32_t names_set; } cp_take_edit;`
  - `int cp_card_edit_take(cp_card *c, int index, const cp_take_edit *e);` (0 ok, -1 bad index; copies originals on first edit)
  - `int cp_card_revert_take(cp_card *c, int index);`
  - `const cp_take *cp_card_take_original(const cp_card *c, int index);` (the take as read from the card)
  - `uint32_t cp_ub_with_date(uint32_t ub, int month, int day, int year2);` and `int cp_ub_swap_month_day(uint32_t ub, uint32_t *out);` (-1 if the swap isn't a valid date)
  - Edits file (TSV, CLI only; apps use JSON): `take<TAB>label<TAB>folder<TAB>slot<TAB>tc<TAB>samples<TAB>field=value…` and `wav<TAB>name<TAB>size<TAB>tref<TAB>field=value…`; fields `scene take note circled ub trk<N>`.

- [ ] **Step 1: Write `tools/tests/edits_test.sh` cases** (skip with a message if `$CP_TEST_CARD`, default `/home/claude/fakecard`, is missing):
  - `convert_edit_fields`: edits take 1 `scene=12A take=3 note=wild circled=1 ub=12112600 trk2=Boom`; converted WAV has bext `dSCENE=12A`, `dTAKE=3`, `dNOTE=wild`, `dUBITS=$12112600`, `dTRK2=Boom`, iXML `<SCENE>12A</SCENE>`, `<TAKE>3</TAKE>`, `<CIRCLED>TRUE</CIRCLED>`, track 2 `<NAME>Boom</NAME>`; audio identical to an unedited convert.
  - `convert_clear_scene`: `scene=` → no dSCENE line, no `<SCENE>`, file named without scene when `--scene-names`.
  - `convert_name_sanitize`: `scene=1/2 take=a:b` with `--scene-names` → file name `1-2_Ta-b_<folder><slot>.WAV`.
  - `sound_report_circled`: sound report has a `Circled` column, `Y` on the edited take, empty elsewhere.
  - `swap_month_day`: unit check through the CLI's `cardpull ub-swap 11122600` → `12112600`; `13052600` → error exit 1.
- [ ] **Step 2: Run `sh tools/tests/edits_test.sh`** — expected: FAIL (unknown option `--edits`).
- [ ] **Step 3: Implement the API, CIRCLED writing, Circled column, sanitizing (`/\:*?"<>|` → `-`) in `cp_make_filename_part`, and the CLI's TSV loader + `ub-swap` command.** Originals kept in a lazily allocated `cp_take *orig` array in `cp_card`; `cp_card_dup` copies both arrays.
- [ ] **Step 4: Run `sh tools/tests/edits_test.sh`** — expected: all PASS; also run with `-fsanitize=address,undefined` build (`/tmp/cp_asan`, see summary command) — no reports.
- [ ] **Step 5: Commit** `git add -- Sources/CardPullCore Sources/cardpull tools/tests && git commit -m "Core: edit take info (scene, take, note, circled, user bits, track names)"`

### Task 2: Conform applies WAV edits and edited TX takes

**Files:**
- Modify: `Sources/CardPullCore/include/cardpull.h`, `Sources/CardPullCore/conform.c`, `Sources/cardpull/main.c`
- Test: `tools/tests/edits_test.sh` (new cases)

**Interfaces:**
- Consumes: `cp_take_edit` (Task 1), the TSV `wav` lines.
- Produces: `typedef struct { const char *name; uint64_t size, tref; cp_take_edit e; } cp_wav_edit;` and `const cp_wav_edit *wav_edits; int nwav_edits;` in `cp_conform_options`.

- [ ] **Step 1: Add cases:**
  - `conform_wav_ub_edit`: copy `manual-fixtures/mirror` to a temp dir and rewrite one file's dUBITS to `12112600` (day-first wrong date); conform with `/home/claude/fakecard_trx` finds no TX audio for it; with a `wav` edit `ub=11122600` for that file it does (report row with a Transmitter), and the output's bext has `dUBITS=$11122600`.
  - `conform_wav_names`: `wav` edit `scene=99 trk2=BOOM2 circled=1` → output iXML SCENE 99, track 2 name BOOM2, CIRCLED TRUE.
  - `conform_tx_take_edit`: a `take` edit on a TX take's `ub` that moves it to another date → that TX take is no longer used ("no transmitter audio").
  - `other_recorder_edit`: an edit on an Other Recorder WAV's `trk1` renames its added track.
- [ ] **Step 2: Run** — expected FAIL.
- [ ] **Step 3: Implement**: a `wav_apply_edit(wavin *w, const char *path, const cp_conform_options *o)` called after every `wav_open` of recorder and other-recorder files (key: base name, file size, `w->tref`), changing `w->ub/has_ub`, scene/take/note/circled and `w->names`; `make_bext`/`make_ixml` write the edited scene/take/note/circled/user bits (replace the dSCENE/dTAKE/dNOTE/dUBITS lines and the iXML elements). Read `<CIRCLED>` into `wavin`. CLI passes TSV `take` lines to `cp_card_edit_take` on the TX cards it opens and `wav` lines as `wav_edits`.
- [ ] **Step 4: Run** — PASS; ASan build clean.
- [ ] **Step 5: Commit** `"Conform: use edited take info"`

### Task 3: Mono conform output

**Files:**
- Modify: `Sources/CardPullCore/include/cardpull.h`, `Sources/CardPullCore/conform.c`, `Sources/cardpull/main.c`
- Test: `tools/tests/mono_test.sh`

**Interfaces:**
- Produces: `int layout;` in `cp_conform_options` (`CP_POLY` default, `CP_MONO`); CLI `--mono`; report column `OutputFiles` (`;`-separated) after `Method`; in mono, `OutputFile` = the file holding the row's transmitter/other-recorder track (recorder-only rows: `_1`).

- [ ] **Step 1: Write `mono_test.sh`**: conform the mirror fixture with the TX card in add mode, once poly, once `--mono`:
  - mono writes `<name>_1.WAV … _<N>.WAV` with N = poly channel count; each file 1 channel; file k's samples equal poly channel k (`wavcheck.py --same-channel`).
  - each file's iXML: TRACK_COUNT 1, CHANNEL_INDEX k, INTERLEAVE_INDEX 1, the poly track-k name, FILE_SET TOTAL_FILES N, FILE_SET_INDEX k, the same FAMILY_UID in all N and different from the source's; bext time reference equal to poly's.
  - report: TX row's OutputFile is the file whose iXML name is `TX LAV02`; OutputFiles lists all N.
  - `--mode tx-only --mono` names `<name>_TX_1.WAV…`; `--mode merge --mono` names `<UB>_<TC>_TX_1.WAV…`.
- [ ] **Step 2: Run** — FAIL.
- [ ] **Step 3: Implement**: `render()` writes either one poly file or N mono files from the same rendered block (one `FILE*` and header per channel; RF64 decided per file); `write_header` takes the channel subset and FILE_SET values. The FAMILY_UID: `<poly base>_<tref hex>_<nch>`.
- [ ] **Step 4: Run** — PASS; ASan clean; poly output byte-identical to before this task (compare against a poly conform from `main`).
- [ ] **Step 5: Commit** `"Conform: one file per track (mono)"`

### Task 4: Master folder layout (both apps' job setup, scans)

**Files:**
- Modify: `Sources/desktop/app.c` (convert out dir, conform/merge job dirs, two-step jobs, mirror scan skip), `Sources/desktop/ui.html` (footer hint, `_Conformed` fallback in the Sync view lookup), `Sources/CardPullApp/CardModel.swift` (same), `Sources/CardPullApp/SyncModel.swift` if it derives folders
- Test: `/tmp/sb/master.js` (Playwright, not committed) + `tools/tests/layout_test.sh` for the server via its HTTP API

**Interfaces:**
- Produces: helper `static void out_sub(char *dst, size_t n, const char *master, const char *kind, const char *name)` in app.c (`kind` = `"Converted"` / `"Conformed"`), creates dirs and the `.cardpull-output` marker; Swift `func outputFolder(_ kind: String, _ name: String) -> URL` in CardModel.

- [ ] **Step 1: Test cases** (desktop server driven over HTTP, as `shots.js` does): convert a take → `<master>/Converted/<folder>/<file>`; conform → `<master>/Conformed/<folder>/`; merge with a day → `<master>/Conformed/Merged_<day>/`; two-step conform from recorder takes → both; `<master>/.cardpull-output` exists; a Find Cards scan over a volume containing the master folder doesn't list it as a mirror card; the Sync tab opens a conform in the new layout and an old `<folder>_Conformed` one.
- [ ] **Step 2: Run** — FAIL.
- [ ] **Step 3: Implement** in app.c and ui.html; mirror the same in CardModel.swift (Find Cards skip, `findCards` depth scan, conform/merge/convert dirs, footer hint text "Results go in Conformed/<folder>").
- [ ] **Step 4: Run** — PASS. Push branch, `gh workflow run build.yml --ref edit-info-mono` — Mac compiles.
- [ ] **Step 5: Commit** `"Master output folder: Converted and Conformed subfolders"`

### Task 5: Desktop server keeps edits

**Files:**
- Modify: `Sources/desktop/app.c` (edits store, endpoints, apply on card open and import, takes JSON fields, conform `wav_edits` and `layout`)
- Test: `tools/tests/server_edits_test.sh` (curl against the server)

**Interfaces:**
- Consumes: Task 1–3 core API.
- Produces:
  - `edits.json`: `{"version":1,"takes":{"<key>":{"scene":"…","take":"…","note":"…","circled":true,"ub":"12112600","trk":{"2":"Boom"}}}}`; take key `t:<label>|<folder>|<slot>|<tc>|<samples>`, WAV key `w:<name>|<size>|<tref>`.
  - `POST edits/set` params `id` (repeatable take ids as in the takes JSON) + any of `scene take note circled ub trk<N>`, plus `swap=1` (Swap Month and Day per take; refuses with `{"error":"…","take":"<id>"}` if any take can't swap, changing nothing).
  - `POST edits/revert` params `id`…
  - takes JSON: each take gains `"edited":["scene","ub",…]` and `"orig":{…}` for edited fields; values shown are the edited ones.
  - conform job params `layout=mono`.

- [ ] **Step 1: Test cases**: set scene/ub on two takes → takes JSON shows them + `edited`; restart the server → still there; revert one → original back; `swap=1` over takes with UB `11122600` and `10122600` → `12112600`, `12102600`; swap including `13052600` → error, nothing changed; a second card opened with the same label but a take with a different TC → not edited; an imported WAV edit survives remove/re-import from another path.
- [ ] **Step 2: Run** — FAIL.
- [ ] **Step 3: Implement**: small JSON reader/writer for edits.json (app.c already has a JSON writer; reading only needs this schema); apply edits after `cp_card_open` and after imports; build `cp_wav_edit` list for conform jobs from imported-WAV edits.
- [ ] **Step 4: Run** — PASS.
- [ ] **Step 5: Commit** `"Windows/Linux: keep take edits"`

### Task 6: Desktop window: Edit Info, markers, Conform File Type

**Files:**
- Modify: `Sources/desktop/ui.html`
- Test: `/tmp/sb/editinfo.js` (Playwright)

**Interfaces:**
- Consumes: Task 5 endpoints and JSON.

- [ ] **Step 1: Playwright cases**: select 2 takes, Ctrl+I opens Edit Info with Scene "Mixed" placeholder when they differ; change only Note → both notes set, scenes unchanged; Circled tri-state; Swap Month and Day over a two-day selection keeps each date (UBits column shows both swapped); Revert to Card; edited cells show the dot; Date sidebar moves the take to its new day; Conform panel File Type Poly/Mono sends `layout=mono`, and the Sync view opens a mono conform's TX row (waveform drawn).
- [ ] **Step 2: Run** — FAIL.
- [ ] **Step 3: Implement**: modal like `postReportBox`; toolbar button, row context menu items, Edit menu shortcut; input `maxlength` 16/8/32/32; Conform panel `seg('conformLayout', …)` stored as `S.set.conformLayout`; Sync view reads 1-channel output files as the TX track.
- [ ] **Step 4: Run** — PASS; `make desktop`, no console errors.
- [ ] **Step 5: Commit** `"Windows/Linux: Edit Info and mono conforms"`

### Task 7: Mac app

**Files:**
- Modify: `Sources/CardPullApp/CardModel.swift` (edits store `EditStore`, apply on load, conform layout and `wav_edits`, Swap/Revert), `Sources/CardPullApp/ContentView.swift` (Edit Info sheet, toolbar button, context menu, ⌘I in Edit menu via `CardPullApp.swift`, edited markers, Conform File Type), `Sources/CardPullApp/SyncModel.swift` (mono output files), `Sources/CardPullApp/CardPullApp.swift`
- Test: CI compile (`gh workflow run build.yml --ref edit-info-mono`); behaviour matches Task 6's cases (run on the user's Mac with computer use if they allow it).

**Interfaces:**
- Consumes: core API (Tasks 1–3); same edits.json schema and keys as Task 5 at `~/Library/Application Support/Card Pull/edits.json`.
- Produces: `final class EditStore { func edit(_ keys: [String], _ change: TakeChange) throws; func revert(_ keys: [String]); func apply(to card: OpaquePointer) }`; `struct TakeChange { var scene, take, note: String?; var circled: Bool?; var ub: UInt32?; var swapMonthDay = false; var trackNames: [Int: String] }`.

- [ ] **Step 1: Implement** per Task 6's behaviour.
- [ ] **Step 2: Push and run the branch build** — expected: macos job success.
- [ ] **Step 3: Commit** `"Mac: Edit Info, mono conforms, master folder"`

### Task 8: Docs, screenshots, prototype, release

**Files:**
- Modify: `docs/manual/README.md` (Edit Info section, Conform File Type, master folder layout, CLI flags), `tools/manual/shots.js` (new picture `21-edit-info.png`; footer hint), `docs/manual/images/*`, `/home/claude/design/gen_proto.py`
- Test: `sh tools/manual/shots.sh`; look at every changed picture.

- [ ] **Step 1: Write the manual sections and add the Edit Info shot.**
- [ ] **Step 2: Run `sh tools/manual/shots.sh`** — expected "pictures" count +1, SCREENS updated; view the new and changed pictures.
- [ ] **Step 3: Update and regenerate the prototype; republish it** (`publish_files`, base version from `list_files`).
- [ ] **Step 4: Branch build green, squash-merge to main, push; confirm the release job and the new tag.**
- [ ] **Step 5: Commit** (part of the squash) `"Edit Info, mono conforms, master output folder"`
