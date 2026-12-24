# Edit Info, Mono conforms, and a master output folder

Approved by the user on 2026-12-23. Applies to the Mac app (SwiftUI), the Windows/Linux app
(C server + `ui.html`), the CLI, and the C core.

## Why

Post keeps getting surprised by the files: a card whose user bits were set day-first
(11:12:26 meaning 11 Dec) is read as 12 Nov, so the Date view, date matching in Conform and
the files' metadata are all wrong; merged poly files didn't import into DaVinci Resolve; and
one Save To folder fills up with card folders, `_Conformed` folders and `Merged_` folders side
by side. The user wants to fix take information once inside Card Pull and have every file it
writes carry the fix, to be able to deliver conforms as one file per track, and to have one
master folder with tidy subfolders.

## Goals

1. **Edit Info**: correct scene, take, note, circled, date (user bits) and track names for one
   or many takes, before converting or conforming.
2. **Mono conforms**: Conform and Merge can write one WAV per track, like Convert already can.
3. **Master folder**: Save To is a master folder; Card Pull puts converts and conforms in
   subfolders it creates.

## Non-goals

- Writing edits back to the cards (user's choice: edits stay in Card Pull; cards are never
  changed). No editing of the WAVs on a mirror card in place.
- Moving or renaming output already written the old way.
- New metadata beyond the fields listed (no editing of timecode, sample rate, tape name).
- A different mono scheme for Convert (it keeps its current `_<n>` naming).

## Anti-goals

- Any change that alters audio samples.
- Edits silently lost: after quitting, re-inserting the card or ejecting and re-importing,
  edits must still be there. Edits must never land on the wrong take.
- Output that is less compatible than today's (the mono files must open everywhere the poly
  files do).

## 1. Edit Info

### What the user sees
- Select one or more takes in the list (recorder takes, transmitter takes, imported WAVs).
  **Edit Info…** in the toolbar, the row's right-click menu and the Edit menu (⌘I / Ctrl+I).
- A sheet with: Scene, Take, Note, Circled (checkbox), Date (MM/DD/YY), and one name field
  per track (transmitter takes have their one or two tracks; for several takes with different
  track counts, names are shown per track number up to the largest count).
- With several takes selected, a field whose values differ shows "Mixed" (placeholder, empty);
  only fields the user changes are applied. Circled has a third, mixed state.
- **Swap Month and Day** button next to Date: swaps the MM and DD of every selected take's
  user bits (each take keeps its own date), for cards whose user bits were set day-first.
  Disabled when a selected take's swapped value would not be a valid date.
- Date edits change the date part of the user bits (the top three bytes, MMDDYY) and keep the
  low byte. A take with no user bits (0) gets `MMDDYY00`.
- **Revert to Card** (in the sheet and the right-click menu): drops the edits of the selected
  takes.
- Edited values show in the list with a small accent dot after the value (Scene, Take, UBits
  columns; track names in the tooltip). The Date sidebar and the UBits column use edited values.

### Where edits live
- Kept by Card Pull, never written to a card.
- Saved in a file in the app's settings folder (Mac: Application Support/Card Pull/edits.json;
  Windows/Linux: the server's config dir, edits.json), so they survive relaunch.
- Key for a card take: card label (cp_card_label) + folder name + slot + start timecode in
  samples + sample count. This survives re-insertion and can't match a different take after a
  card is re-formatted (the timecode and length won't both match).
- Key for an imported WAV: file name + size + BWF time reference (not the full path, so the
  same file mounted at another path still matches).
- An edit record holds only the fields that were changed, plus the original values (for the
  list's "edited" marker and for Revert).

### Where edits apply
- **Convert**: the take's bext (dSCENE, dTAKE, dNOTE, dUBITS, dTRKn), iXML (SCENE, TAKE, NOTE,
  CIRCLED, TRACK names, user bits) and file names when "Name Files by Scene & Take" is on.
- **Sound report** (Convert and Conform's TX sound report): the edited values; a Circled column.
- **Conform / Merge**: date matching uses the edited user bits of transmitter takes and of
  recorder WAVs; output files carry edited scene/take/note/circled/user bits and recorder track
  names; transmitter track names ("TX LAV02") are unchanged unless the TX take's track name
  was edited.
- **Other Recorder** files: their edits (they're imported WAVs if the user imported them).
- **Post report**: reads the conformed files and reports, so it follows.
- The list, Date sidebar, UBits column, player titles.

### Core API (C)
- Add `uint8_t circled;` to `cp_take` (read as 0 from cards).
- `typedef struct { unsigned set; char scene[17], take[9], note[33]; int circled; uint32_t
  userbits; char track_names[CP_MAX_TRACKS][33]; uint32_t names_set; } cp_take_edit;`
  with `set` bits CP_EDIT_SCENE, _TAKE, _NOTE, _CIRCLED, _UB (names via names_set mask).
- `int cp_card_edit_take(cp_card *c, int index, const cp_take_edit *e);` changes the in-memory
  take (the card keeps a copy of the original on first edit); `cp_card_revert_take(c, index)`;
  `const cp_take *cp_card_take_original(const cp_card *c, int index)`.
- `cp_card_dup` copies the edited takes (it already copies the take array).
- Imported WAVs: `cp_conform_options` gets `const cp_wav_edit *wav_edits; int nwav_edits;`
  where `cp_wav_edit { const char *name; uint64_t size, tref; cp_take_edit e; }` (the same key
  the apps store). Conform applies an edit when it opens a recorder or other-recorder WAV whose
  file name, size and time reference match, wherever the file is (imported, a Recorder Files
  folder, a sound report's paths). *Builder's call: matching by key in the core, so the apps
  don't have to resolve paths for folders they never listed.*
- Imported WAVs read `<CIRCLED>` from their iXML when present.
- CLI: `cardpull edit` is not needed; `cardpull convert|conform --edits FILE.json` loads the
  same JSON the apps save (used for testing).

## 2. Mono conforms

- Conform panel (all modes, Merge included): **File Type: Poly / Mono** (same control as
  Convert's, defaulting to Poly). Stored separately from Convert's choice.
- Mono writes, for each output, one WAV per track: `<name>_1.WAV`, `<name>_2.WAV`, … (the poly
  name with `_<track number>`), in the same folder. `_TX` and `Merged` names get the same
  suffix (`…_TX_1.WAV`).
- Each file: the same bext and timecode as the poly file would have, iXML TRACK_LIST with its
  one track (CHANNEL_INDEX = its track number in the set, INTERLEAVE_INDEX 1, its name), and
  FILE_SET with TOTAL_FILES = number of tracks, FILE_SET_INDEX, and one FAMILY_UID shared by
  the set (new, not the source's), the way multi-file mono recorders write them.
- Conform Report: OutputFile names the file holding the row's transmitter (or other-recorder)
  track, so the Sync view keeps working; rows for the recorder file list the first file. A new
  column OutputFiles lists the whole set ("name_1.WAV;name_2.WAV;…").
- The Sync view's waveform/apply paths read the transmitter track from its mono file when the
  report row's file has one channel.
- Option in core: `cp_conform_options.layout` (CP_POLY default / CP_MONO). CLI:
  `cardpull conform --mono`.
- Builder: write mono by opening all N files and splitting each rendered block; RF64 decision
  per file.

## 3. Master folder

- **Save To** is the master folder (the setting keeps its value; the label stays "Save To", with
  a small line under it: "Converts go in Converted, conforms in Conformed").
- Layout:
  - Convert: `<master>/Converted/<card folder>/…` (today `<master>/<card folder>/…`).
  - Conform: `<master>/Conformed/<folder>/…` (today `<master>/<folder>_Conformed`).
  - Merge: `<master>/Conformed/Merged_<date>/…` (or `Merged`).
  - Conform from recorder takes (the two-step job): the recorder takes convert into
    `Converted/<folder>` first, then conform into `Conformed/<folder>`.
- Subfolders are created as needed. Re-running a job writes into the same subfolder, so Skip
  Existing Files and re-conforms behave as now.
- Card Pull writes a hidden marker file `.cardpull-output` in the master folder. Find Cards and
  mirror-card scans skip any folder holding that marker, and folders named `Converted` /
  `Conformed` inside it, as they skip `_Conformed` folders today.
- Anything that today finds a conform's recorder files from its folder name (`_Conformed`
  fallback in the Sync view, report lookups) learns the new layout and keeps the old one.
- Post report: written where it is today (with the conform it reports on).
- Footer hint: "Results go in Conformed/<folder>" / "Converted/<folder>".

## Approaches

**Edit Info: where edits are stored and applied**
- *A. Edits kept by the apps and applied by changing the in-memory takes (chosen).* One
  core call changes the take everywhere it's used (list, convert, conform, reports), because
  all of them read the opened card. Imported WAVs, which aren't cards, get a small list in the
  conform options. Cheap, and nothing on disk changes.
- *B. Edits passed to every job as an option list.* Every core function (convert, sound
  report, conform, list JSON) would need to look edits up; easy to miss one.
- *C. Write edits into files.* Rejected by the user (cards stay untouched), and impossible for
  recorder takes on the card.

**Mono conforms**
- *A. Write N mono files directly while rendering (chosen).* One pass, no temporary space.
- *B. Write the poly file, then split it.* Simpler code, but twice the disk writes and needs
  space for both.

**Master folder**
- *A. Fixed subfolders Converted / Conformed (chosen)* — what the user asked for.
- *B. By day first (`<day>/Converted`)* — not asked for; dates come from user bits, which can
  be wrong (the reason for Edit Info).

## Constraints

- No Swift compiler locally: the Mac app is only compiled in CI; test the core and the
  Windows/Linux window here.
- `ui.html` changes need `make desktop` before testing; CLAUDE.md: retake manual screenshots
  when the window changes; keep the prototype updated.
- Persisted edit keys must not collide across cards.

## Builder's calls

- Matching imported-WAV edits by key inside the core (above).
- Swap Month and Day validates each take (month 1–12, day 1–31) and skips none silently: if
  any selected take can't be swapped, the button is disabled with a tooltip naming it.

- Exact layout of the Edit Info sheet within the app's existing style.
- The accent marker's look.
- JSON schema of edits.json (versioned, `{"version":1,"takes":{key:{field:value…}}}`).
- How the desktop server keeps edits (server-side, so jobs see them; the UI calls
  `edits/set` and `edits/revert` endpoints).
