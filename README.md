# Card Pull

A Mac app and command-line tool that converts recordings on Zaxcom **Deva / Nova / Maxx-style** recorder media
(`ZFILES/ZDIR.ZZZ` + `ZBLK####.ZAX`) and Zaxcom **wireless-transmitter (TRX / ZFR) cards** (`<unit>/ZDIR.ZZZ`)
into Broadcast WAV files, with the same layout and metadata that ZaxConvert produces.
It's an independent reimplementation: it contains no code, artwork, or names from the original app.

**[User Manual](docs/manual/README.md)**: how to load cards, convert, conform and check sync, with photos.

## Build

Requires macOS 13+ and Xcode or the Xcode Command Line Tools (`xcode-select --install`).

Easiest: double-click **Build Card Pull.command** in Finder. It installs Apple's Command Line Tools if needed
(run it again afterwards), builds the app, installs it in `/Applications` (or `~/Applications` if that isn't
writable) and opens it. If the build fails, the output is saved in `build-log.txt`.

## Updating

Choose **Card Pull → Check for Updates…**, or double-click **Update Card Pull.command**. It downloads the latest code
from GitHub, shows what's new, rebuilds, replaces the installed app and reopens it. If you're already up to date it
just says so.

The first time, it links your CardPull folder to GitHub and asks you to sign in to GitHub once in your browser (the
repository is private). It uses GitHub's official command-line tool for that; if it isn't installed, a copy is
downloaded to `~/Library/Application Support/CardPull`. After that, updates don't ask again. If you move the
CardPull folder, use the updater in its new location once; the app then remembers the new place.

Or from Terminal:

```sh
./build_app.sh              # → build/Card Pull.app and build/cardpull
./build_app.sh universal    # Apple silicon + Intel
make                        # command-line tool only (plain C, also builds on Linux)
```

The first time you open the app, macOS may ask to allow access to removable volumes. Because the app is ad-hoc signed,
right-click → **Open** the first time if Gatekeeper blocks it.

## Windows and Linux

Download from the repository's **Releases** page (**Card Pull — latest build**), rebuilt by GitHub on every push:

* **Windows 10/11:** unzip `Card-Pull-Windows-x64.zip` and run `CardPull.exe`. It opens in its own window (an
  Edge app window). Windows may warn the first time because the app isn't signed: choose *More info → Run anyway*.
* **Linux (x86-64):** `chmod +x Card-Pull-Linux-x86_64.AppImage` and run it. It opens in a Chrome/Chromium/Edge
  app window if one is installed, otherwise in your default browser. `./Card-Pull…AppImage --cli …` runs the
  command-line tool.

It's the same window as the Mac app — Files and Sync views, Convert and Conform, sound reports, Find Cards (drive
letters on Windows; `/media`, `/run/media` and `/mnt` on Linux, including mirror cards) — around the same core, so
the files it writes are identical. Settings are kept in `%APPDATA%\Card Pull` or `~/.config/card-pull`. AAC needs
macOS; MP3 and WAV work everywhere. Under the hood it's a small server on `127.0.0.1` that only answers its own
window (each launch gets a secret token); closing the window quits it a few seconds later, unless a job is running.

Build it yourself with `make desktop` (Linux: gcc; Windows: MSYS2 UCRT64 with gcc, make and python) — see
`.github/workflows/build.yml`. After editing `Sources/desktop/ui.html`, run `python3 tools/embed_ui.py`.

## The app

1. **Add Cards** (pick the card root, its `ZFILES` folder, or `ZDIR.ZZZ`), or **Find Cards** to scan `/Volumes`.
   **Import Audio** lists WAV / BWF files from outside a card (or folders of them) with your takes, by date and
   timecode from their metadata, marked **WAV**; they're listed only, not converted or conformed.
   Recorder and transmitter cards can be loaded together.
2. The sidebar groups takes **by date** (from user bits, or a `MMDDYY…` folder name; months collapse, the newest
   starts open) or **by card & folder** (cards start collapsed).
   A day shows its recorder and transmitter takes in one list sorted by timecode; the **Source** column marks each
   `REC` or `TX`, and **Transmitter** shows which transmitters were recording during each recorder take. Filter with
   All / Recorder / Transmitter / Needs a transmitter. Select takes (click, ⌘-click / shift-click, **Select All**);
   right-click a day, card or folder to select all of its takes.
3. In the right-hand panel, **Convert** holds the output options and the Convert button (⌘↩); **Conform** lines
   transmitter audio up with recorder takes (see below). Files go to `<output>/<folder>/`.
4. **Appearance**: Dark (default), Daylight or System, from View ▸ Appearance. **File ▸ Add Cards** (⌘O) picks a
   card by hand; **Find Cards** scans `/Volumes`.

**Conform in the app:** pick a mode, then choose where the **Recorder files** come from: the selected recorder
takes (converted first as poly WAVs with a sound report), a **mirror card or BWF folder** (every WAV in it is used as
it is, a few folders deep; nothing is written to it), or an existing **sound report**. Results go to
`<output>/<folder>_Conformed/` with a `ConformReport.csv`; **Merge transmitters** writes to `<output>/Merged_<MMDDYY>/`
for the selected day. Files without user bits take their date from a `MMDDYY` folder in their path. **Find Cards** also spots a
recorder's mirror card (a volume of Zaxcom Broadcast WAV files) and sets it as the recorder files for Conform.

**Sync tab:** switch **Files / Sync** at the top. It lists the files conformed this session (or open any
`ConformReport.csv`) with their latency. For each one it shows the recorder track against the transmitter take, at
the loudest onset or wherever you click on the whole-file overview: **Before conform** (the transmitter card at
its stamped timecode, with a slider to shift it and **Snap to Measured**) or **After conform** (the transmitter
track in the conformed file), overlaid or stacked, ±10/25/75 ms, plus the cross-correlation. **▶ Both** plays the
recorder in the left ear and the transmitter in the right. Load the transmitter card to see it before conform.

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

Wireless latency is removed automatically. Card Pull cross-correlates short windows of the transmitter against every
recorder track, finds the one carrying the same mic, and fits the delay plus the transmitter's clock drift per
transmitter take (pooling every recorder file it overlaps). On a real day's work the latency was 9–24 ms, varying by
transmitter take, with ~1.4 ppm of drift; after conforming, the transmitter track matched the recorder's track to
within about one sample (0.02 ms). `ConformReport.csv` lists, per file, the transmitter take used, the matched
track, the latency at start and end, the drift and any gain applied. Use `--no-align --offset MS` for a fixed delay.

```sh
cardpull conform /Volumes/ZAXCOMSD -o ~/Desktop/Conformed --mode add --report ~/Desktop/111226_RELIANT/SoundReport_111226_RELIANT.csv
cardpull conform /Volumes/ZAXCOMSD -o ~/Desktop/Conformed --mode add --recorder-dir /Volumes/MIRROR   # BWF files as they are
cardpull conform /Volumes/TX1 /Volumes/TX2 -o ~/Desktop/Merged --mode merge --date 111226
```

## Command line

```sh
cardpull list /Volumes/PRIMARY128G
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out                       # everything, poly 24-bit
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out --folder 083126 --take 2 --mono --bits 16
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out --tracks 1,4 --scene-names
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out --rate 44100 --bits 16 --max-size 2G
cardpull convert /Volumes/PRIMARY128G -o ~/Desktop/Out --from 10:45:40:00 --to 10:46:00:00
cardpull convert /Volumes/ZAXCOMSD -o ~/Desktop/Out                          # transmitter card → 48 kHz BWF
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
