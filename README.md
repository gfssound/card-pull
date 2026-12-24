# Card Pull

[![Build](https://github.com/gfssound/card-pull/actions/workflows/build.yml/badge.svg)](https://github.com/gfssound/card-pull/actions/workflows/build.yml)

An app for Mac, Windows and Linux, plus a command-line tool, that converts recordings on Zaxcom **Deva / Nova / Maxx-style**
recorder media (`ZFILES/ZDIR.ZZZ` + `ZBLK####.ZAX`) and Zaxcom **wireless-transmitter (TRX / ZFR) cards** (`<unit>/ZDIR.ZZZ`)
into Broadcast WAV files, with the same layout and metadata that ZaxConvert produces. It also conforms transmitter
audio to the recorder's files, removing the wireless latency, and shows the result in a Sync view. A Playback tab
plays any take or WAV with each track soloable and mutable, and imported recorder files are checked for RF dropouts.
Cards are only ever read. It's an independent reimplementation: it contains no code, artwork, or names from the original app.

**[User Manual](docs/manual/README.md)**: how to load cards, convert, conform and check sync, with photos.

## Download

Every change to the code is published as a new numbered version on the
[Releases](https://github.com/gfssound/card-pull/releases/latest) page (0.1.5, 0.1.6, …); the newest is marked
**Latest**.

| | Download | First launch |
| --- | --- | --- |
| **Mac** (macOS 13+, Apple silicon and Intel) | [Card-Pull-macOS.zip](https://github.com/gfssound/card-pull/releases/download/latest/Card-Pull-macOS.zip): unzip, drag **Card Pull** to Applications | The app isn't notarized: right-click → **Open**, or **System Settings → Privacy & Security → Open Anyway** |
| **Windows 10/11** | [Card-Pull-Windows-x64.zip](https://github.com/gfssound/card-pull/releases/download/latest/Card-Pull-Windows-x64.zip): unzip, run `CardPull.exe` | If SmartScreen warns: **More info → Run anyway** |
| **Linux** (x86-64) | [Card-Pull-Linux-x86_64.AppImage](https://github.com/gfssound/card-pull/releases/download/latest/Card-Pull-Linux-x86_64.AppImage): `chmod +x` it and run it | Opens in a Chrome/Chromium/Edge app window, or your default browser |

No GitHub account is needed to download or update.

## Updating

Card Pull checks GitHub for a newer build **each time it opens**. If there is one, a pop-up shows the release notes
(what's changed since your build) with **Update Now** and **Later**; if you're up to date, or offline, it says
nothing. **Check for Updates** (Card Pull menu on the Mac, status bar on Windows/Linux) checks on demand.

**Update Now** downloads the new version, swaps it in and reopens Card Pull, all inside the app: no Terminal, no
Xcode, no browser. Settings are kept. If the download or swap fails, your current copy is left as it was.

* **Mac:** downloads the latest Mac build and replaces the app where it is (Applications, ~/Applications or
  elsewhere). If macOS is running it from a temporary place (opened straight from Downloads), or you can't write to
  its folder, Card Pull tells you and downloads it in the browser instead.
* **Windows:** a hidden helper downloads the new zip, replaces the files once Card Pull has closed and starts it
  again; the window reconnects by itself.
* **Linux (AppImage):** the same, with `curl` or `wget`. The `.tar.gz` version opens the download in your browser.

Building from source on a Mac? **Update Card Pull.command** still pulls the latest code and rebuilds.

## Build from source (Mac)

Requires macOS 13+ and Xcode or the Xcode Command Line Tools (`xcode-select --install`).

Easiest: download the code (**Code → Download ZIP**, or `git clone https://github.com/gfssound/card-pull.git`) and
double-click **Build Card Pull.command** in Finder. It installs Apple's Command Line Tools if needed (run it again
afterwards), builds the app, installs it in `/Applications` (or `~/Applications` if that isn't writable) and opens
it. If the build fails, the output is saved in `build-log.txt`.

Or from Terminal:

```sh
./build_app.sh              # → build/Card Pull.app and build/cardpull
./build_app.sh universal    # Apple silicon + Intel
make                        # command-line tool only (plain C, also builds on Linux)
```

The first time you open the app, macOS may ask to allow access to removable volumes. Because the app is ad-hoc signed,
right-click → **Open** the first time if Gatekeeper blocks it.

## Windows and Linux

It's the same window as the Mac app (Files and Sync views, Convert and Conform, sound reports, Find Cards: drive
letters on Windows; `/media`, `/run/media` and `/mnt` on Linux, including mirror cards) around the same core, so
the files it writes are identical. Settings are kept in `%APPDATA%\Card Pull` or `~/.config/card-pull`. AAC needs
macOS; MP3 and WAV work everywhere. `./Card-Pull…AppImage --cli …` runs the command-line tool on Linux, and
`cardpull-cli.exe` is the command-line tool on Windows. Under the hood it's a small server on `127.0.0.1` that only
answers its own window (each launch gets a secret token); closing the window quits it a few seconds later, unless a
job is running.

Build it yourself with `make desktop` (Linux: gcc; Windows: MSYS2 UCRT64 with gcc, make and python); see
`.github/workflows/build.yml`. After editing `Sources/desktop/ui.html`, run `python3 tools/embed_ui.py`.

## Releases

Every push to `main` builds all three platforms on GitHub Actions and publishes them as the next version: one more
than the newest `v*` tag (0.1.4 → 0.1.5), or the number in `VERSION` when that's higher (put `0.2.0` there to start
0.2.0). `tools/set_version.sh` stamps the number into the apps before building (a build from source works out
the same number itself: the higher of `VERSION` and the newest release tag it's built on, via `tools/build_version.sh`), and the release notes come from
`docs/release-notes/<version>.md` if there is one, otherwise from the commit messages since the last version. It
also refreshes the rolling **latest build** release, which copies from before 0.1.5 use to update. To publish a
particular number, open **Actions → Build → Run workflow** and type it.

## The app

1. **Add Cards** (pick the card root, its `ZFILES` folder, or `ZDIR.ZZZ`), or **Find Cards** to scan `/Volumes`.
   **Import Audio** lists WAV / BWF files from outside a card (or folders of them) with your takes, by date and
   timecode from their metadata, marked **WAV**. They can be selected, played and removed, and are checked for RF
   dropouts; Convert and Conform work from cards, so they skip them. **Remove ▾** (next to Select All / Clear) takes the
   selected files, or a whole card, out of Card Pull; nothing on disk is deleted.
   Recorder and transmitter cards can be loaded together.
2. The sidebar groups takes **by date** (from user bits, or a `MMDDYY…` folder name; months collapse, the newest
   starts open) or **by card & folder** (cards start collapsed).
   A day shows its recorder and transmitter takes in one list sorted by timecode; the **Source** column marks each
   `REC`, `TX` or `WAV` (imported), and **Transmitter** shows which transmitters were recording during each recorder
   take. In the date view, **File Filter** shows All, Recorder or Transmitters. Select takes (click, shift-click,
   **Select All**); right-click a day, card or folder to select all of its takes.
3. In the right-hand panel, **Convert** holds the output options and the Convert button (⌘↩); **Conform** lines
   transmitter audio up with recorder takes (see below). Files go to `<output>/<folder>/`. While it works, a progress
   window shows the stage, time left, takes done and the latest take, with **Stop** and **Hide** (the far right of the
   status bar then keeps the percentage and time left; **Show Progress** brings the window back). It ends with the
   result and **Show in Finder** / **Show Folder**.
4. **Appearance**: Dark (default) or Daylight from the sun / moon button at the right of the top bar; System too
   from View ▸ Appearance. **File ▸ Add Cards** (⌘O) picks a
   card by hand; **Find Cards** scans `/Volumes`.

**Conform in the app:** pick a mode, then choose where the **Recorder files** come from: the selected recorder
takes (converted first as poly WAVs with a sound report), a **mirror card or BWF folder** (every WAV in it is used as
it is, a few folders deep; nothing is written to it), or an existing **sound report**. Results go to
`<output>/<folder>_Conformed/` with a `ConformReport.csv`; **Merge transmitters** writes to `<output>/Merged_<MMDDYY>/`
for the selected day. Each run also writes one **post report** for post production (`PostReport_<folder>.csv` and
`.pdf`, plus `TransmitterWorkflow_<folder>.pdf`): **Post Report ▸ Configure…** in the Conform panel picks its columns
(the sound report's and the conform's) and their order, the header details (production, mixer, phone, email, notes), and
whether ConformReport.csv and the sound reports are kept too. Files without user bits take their date from a `MMDDYY` folder in their path. **Find Cards** also spots a
recorder's mirror card (a volume of Zaxcom Broadcast WAV files): it lists the card's files under the card's name, as
recorder files to select and conform.

**Playback tab:** plays the takes shown in Files (card takes are turned into a temporary WAV first) or any WAV you
open, with a strip per track: its waveform across the whole file (click to play from there; dropouts marked in red;
a playhead across every track), **S** solo, **M** mute (instant, while playing; several tracks can be soloed), a
level meter, and links to any dropouts. Space plays and pauses.

**RF dropout check:** each imported WAV is scanned per track for places where the audio stops dead (the same sample
value, usually digital silence, for 3 ms or more) in the middle of sound; clipping, file edges and mostly-silent tracks
are ignored. Files with dropouts get a ⚠, and **⚠ Dropouts in N Files** in the status bar opens a report that says, per
track, whether to **replace** it from a loaded transmitter card that covers the time (Conform → Replace a Track) or to
**import** the transmitter card first. `cp_dropouts_scan` in the core does the work.

**Sync tab:** switch **Files / Sync** at the top. It lists the files conformed this session (or open any
`ConformReport.csv`) with their latency. For each one it shows the recorder track against the transmitter take, at
the loudest onset or wherever you click on the whole-file overview: **Before conform** (the transmitter card at
its stamped timecode; drag it or use the slider to shift it, or **Snap to Measured**) or **After conform** (the
transmitter track in the conformed file), overlaid or stacked, ±10/25/75 ms, plus the cross-correlation and its
GCC-PHAT peak. **Apply** conforms that one file again with the transmitter at the shift you chose, replacing the
conformed file and its rows in `ConformReport.csv` (`cardpull resync` does the same from the command line). **▶ Both**
plays the recorder in the left ear and the transmitter in the right. Load the transmitter card to see it before conform.

Formats: **WAV** (Broadcast WAV, the default), **MP3** (bundled LAME encoder) or **AAC** (.m4a, macOS's encoder),
at 128–320 kbps. MP3 and AAC files are mono or stereo, so a poly take with more than two selected tracks becomes one
file per track; files at rates other than 32/44.1/48 kHz are converted (47.952/48.048 kHz are stamped as 48 kHz).
MP3s carry ID3 tags (title, folder, track name, timecode, user bits, scene/take/note). Conform always works from WAV.

Options: BWF Poly / BWF Mono / RF64 Poly; 16-bit, 24-bit, or 32-bit float; sample-rate conversion (32, 44.1, 48 or
48.048 kHz); maximum file size (4 GB / 2 GB / 1 GB / 660 MB); a timecode range (From/To); track selection (1–24);
scene/take file-name prefix; TC pull-up / pull-down and a timecode offset (applied to the BWF time reference);
"stamp 47.952/48.048 kHz as 48 kHz"; skip existing files; per-folder sound report CSV. Settings are remembered.

* **Timecode range** converts only the part of each take between From and To (HH:MM:SS:FF, read at each take's frame
  rate). Takes entirely outside the range are skipped; trimmed files get the time reference of their new start.
* **Max file size** splits long takes into parts named `…_p2.WAV`, `…_p3.WAV`; each part has its own time reference, so
  they line up on a timeline. Plain WAV output always splits at 4 GB (WAV can't hold more); RF64 has no limit unless set.
* **Sample-rate conversion** uses a Kaiser-windowed sinc resampler (64 zero crossings) with exact output positions, so
  long takes don't drift. Measured: flat to ±0.0001 dB, 108–125 dB SNR on test tones, aliasing below −105 dB, and on
  real recordings within −111 to −134 dBFS of SoX's high-quality resampler. Samples that overshoot full scale after
  resampling are clipped.

### Transmitter (TRX / ZFR) cards

Transmitter cards record 32 kHz audio in Zaxcom's sub-band codec, up to 500 segments per card whatever its size.
Card Pull lists each recorded segment as a take (named after the transmitter, e.g. `LAV02`), decodes it, and converts to 48 kHz by default (or 44.1,
48.048 or native 32 kHz with the sample-rate option). Files are named like ZaxConvert's: `<userbits>_<HHMMSS>_<name>_<###>.WAV`.
Bit depth, timecode range, max file size (splits at the card's internal sync points), pull-up/down, timecode offset,
RF64 and sound reports all work. A segment left open (transmitter switched off or battery died mid-recording) is
recovered up to where its audio stops.

### Conform transmitters to recorder files

`cardpull conform` lines transmitter audio up with recorder files by date (user bits) and timecode:

* `--mode add` — the recorder file plus a `TX <unit>` track for each transmitter
* `--mode tx-only` — a new polywav of just the transmitters, matching each recorder file's timecode and length
* `--mode replace` — the recorder file with one track replaced by its transmitter (e.g. after a dropout);
  by default the track that matches the transmitter, level-matched, renamed `<track> TX`
* `--mode merge` — no recorder: one polywav per stretch of shared transmitter timecode (`--date MMDDYY` for one day)

Wireless latency is removed automatically. Card Pull compares windows of the transmitter with every recorder track,
finds the one carrying the same mic, and fits the delay plus the transmitter's clock drift per transmitter take
(pooling every recorder file it overlaps). Each window is measured two ways: plain cross-correlation, and GCC-PHAT,
which weighs every frequency from 100 Hz to 8 kHz equally so a receiver's low-end phase shift can't pull it. The
method whose windows sit more tightly on their line is used, and the report's **Method** column says which. On the
Nov 12 cards GCC-PHAT was 40–60× more consistent and found matches plain correlation missed. On a real day's work the latency was 9–24 ms, varying by
transmitter take, with ~1.4 ppm of drift; after conforming, the transmitter track matched the recorder's track to
within about one sample (0.02 ms). `ConformReport.csv` lists, per file, the transmitter take used, the matched
track, the latency at start and end, the drift, any gain applied and the measuring method. Use `--no-align --offset MS` for a fixed delay.

```sh
cardpull conform /Volumes/ZAXCOMSD -o ~/Desktop/Conformed --mode add --report ~/Desktop/111226_RELIANT/SoundReport_111226_RELIANT.csv
cardpull conform /Volumes/ZAXCOMSD -o ~/Desktop/Conformed --mode add --recorder-dir /Volumes/MIRROR   # BWF files as they are
cardpull conform /Volumes/TX1 /Volumes/TX2 -o ~/Desktop/Merged --mode merge --date 111226
cardpull postreport -o ~/Desktop/Conformed --production "Oticon" --mixer "Ferris Shaheen" ~/Desktop/Conformed/111226_RELIANT
```

More options: `--mono` writes one file per track (`NAME_1.WAV`, `NAME_2.WAV`…, marked as one set);
`--other DIR[=NAME]` adds another recorder's poly WAVs (jammed to the same timecode), placed by timecode;
`--edits FILE` applies take-info corrections (the same edits the apps' Edit Info keeps), one per line, tab-separated:
`take <label> <folder> <slot> <tc samples> <samples> field=value…` (`cardpull keys <card>` prints those keys) or
`wav <file name> <size> <time reference> field=value…`, with fields `scene`, `take`, `note`, `circled=0|1`,
`ub=<8 hex digits>` and `trk<N>=<name>`. `cardpull convert` takes `--edits` too, and `cardpull resync` takes
`--other` and `--edits` so a file conformed again keeps them. `cardpull ub-swap 11122600` prints user bits with month
and day swapped.

`cardpull postreport` writes the post report from one or more conform folders; `--columns fileid,file,tc,scene,take,tx,latency`
picks the columns (run it with no folder to list them), `--no-csv`, `--no-pdf` and `--no-workflow` leave files out.

## Command line

```sh
cardpull list /Volumes/PRIMARY128G
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out                       # everything, poly 24-bit
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out --folder 083126 --take 2 --mono --bits 16
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out --tracks 1,4 --scene-names
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out --rate 44100 --bits 16 --max-size 2G
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out --from 10:45:40:00 --to 10:46:00:00
cardpull convert /Volumes/ZAXCOMSD -o ~/Desktop/Out                          # transmitter card → 48 kHz BWF
cardpull convert /Volumes/ZAXCOMSD -o ~/Desktop/Out --threads 4              # 4 takes at once (default: 1 per core, up to 8)
```
Run `cardpull` with no arguments for all options.

## Output format

Each WAV has a fixed 6144-byte header: `bext` (description lines `dUBITS`, `dSCENE`, `dTAKE`, `dNOTE`, `dTAPE`, `dFRAMERATE`,
`dTRKn`; originator; origination date/time; time reference = start timecode in samples since midnight; coding history),
`fmt `, a 512-byte `zfil` chunk, and a space-padded `iXML` chunk (scene, take, tape, note, speed, track list with channel
index/interleave index/name/default mix, file set, BEXT block), followed by `data`. Poly files are named `<folder><take###>.WAV`;
mono files add `_<track>`; with the scene/take option, names are `<scene>_T<take>_<folder><###>`.

## Verification

The converter was checked against the original ZaxConvert 6.73 conversion engine on real card data: 12 takes chosen to cover
2–10 track layouts, 24/23.976/29.97DF frame rates, tracks above 10 (alternate name layout), default-mix flags, notes,
and a take spanning two ZBLK files; each in poly/mono × 16/24/32-float, plus track subsets, scene/take naming, pull-up,
pull-down, timecode offset and RF64. All 88 runs produced byte-identical WAV files and sound reports
(`--compat-zaxconvert` mode). Split parts were checked to concatenate to exactly the unsplit audio, and trimmed ranges to
be exact sample slices with correct time references.

Transmitter cards were checked the same way on a real card (31 segments, 23.976/24/29.97DF): every segment converted
byte-identical to ZaxConvert, plus 16-bit, 32-bit float, 32/44.1/48.048 kHz output, pull-up, pull-down, positive and
negative timecode offsets, RF64, timecode ranges and sound reports. The decoder and 32 kHz → 48 kHz filter reproduce
ZaxConvert's arithmetic exactly, including the fused multiply-adds of its Apple-silicon build.

## Differences from ZaxConvert

* **Correct recording dates.** ZaxConvert decodes the user-bits date incorrectly (each two-digit BCD value is masked to
  4 bits), so a take recorded on 2026-08-31 is stamped 2010-08-15. Card Pull writes the real date.
  `--compat-zaxconvert` reproduces the original behaviour exactly (also sets the originator to ZaxConvert's).
* **Faster.** Card Pull converts several takes at once (one per CPU core, up to 8, longest first) and reads cards in
  1 MB pieces. On an Apple-silicon Mac with two transmitter cards (89 segments, 43.8 GB of 48 kHz output) it took 80 s
  where ZaxConvert took 8–10 minutes; a recorder card day (87 takes, 1.9 GB) took 2 s against ZaxConvert's 17 s or
  less (both with the card data already cached; Card Pull's first read of that card took 19 s). Files are identical
  to converting one take at a time. `cardpull convert --threads N` sets the number of takes at once. Conform measures
  several recorder files at once too, with a faster latency measurement: five files went from 7.7 s to 2.4 s on a
  2-core machine (more cores, more gain).
* BWF originator / coding history say `Card Pull`.
* Sample-rate conversion, max file size and timecode range work on Deva/Nova-style cards. ZaxConvert 6.73 shows these
  options but applies them only to TRX transmitter cards; for Deva-style media it ignores them (verified by running its
  conversion engine with each setting changed: output was identical).

## Not supported (yet)

* Emergency Recover for recorder media, and the transmitter cards' battery log.
* Tags in AAC files (MP3s are tagged).

## Third-party code

MP3 encoding uses [LAME](https://lame.sourceforge.io) 3.100, under the GNU LGPL v2 (`Sources/LAME/COPYING`). Its
encoder source is included unmodified in `Sources/LAME/src` (plus a hand-written `config.h`), so it can be rebuilt or
replaced; if you distribute Card Pull, include that license and offer the LAME source.
