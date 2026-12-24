# Card Pull User Manual

Card Pull turns Zaxcom recorder cards (Deva, Nova) and transmitter cards (TRX, ZFR) into Broadcast WAV files, lines transmitter audio up with the recorder, and shows you the offset it removed. It runs on macOS 13 or later, Windows 10/11 and Linux. Cards are only ever read, never written to.

The photos in this manual come from Card Pull 0.1.0 with a real day of cards loaded (Nov 12, scene 101 onward, transmitter LAV02). The Mac, Windows and Linux versions share the same window, so they apply to all three.

- [Getting started](#getting-started)
- [The window at a glance](#the-window-at-a-glance)
- [Loading audio](#loading-audio)
- [Browsing takes](#browsing-takes)
- [Converting](#converting)
- [Conforming transmitter cards](#conforming-transmitter-cards)
- [Checking sync](#checking-sync)
- [Playback](#playback)
- [RF dropout check](#rf-dropout-check)
- [Output files and reports](#output-files-and-reports)
- [Settings and updates](#settings-and-updates)
- [Troubleshooting and tips](#troubleshooting-and-tips)

## Getting started

Install Card Pull, choose where its files go, and you can convert your first card in four steps. Downloads are on the **Releases** page of the `gfssound/card-pull` repository on GitHub.

| Platform | Install | First launch |
| --- | --- | --- |
| macOS 13 or later | Unzip `Card-Pull-macOS.zip` and drag **Card Pull** to Applications. | Right-click the app and choose **Open**. If that isn't offered, use **System Settings → Privacy & Security → Open Anyway**. |
| Windows 10/11 | Unzip `Card-Pull-Windows-x64.zip` and keep the folder together. | Run `CardPull.exe`. If SmartScreen warns, choose **More info → Run anyway**. It opens in its own Edge app window. |
| Linux (x86-64) | Make the AppImage executable: `chmod +x Card-Pull-*-Linux-x86_64.AppImage`. | Run it. It opens in a Chrome, Chromium or Edge app window, or your default browser. |

Then:

1. Insert the recorder card and any transmitter cards, and click **Find Cards**.
2. Under **Save To** at the bottom of the right-hand panel, click **Choose…** and pick an output folder. It's your master folder: Card Pull puts converts in a **Converted** folder inside it and conforms in **Conformed**.
3. Pick a day in the sidebar and tick the takes you want.
4. Click **Convert**. A progress window shows how it's going.

![Card Pull's folder browser on Windows and Linux](images/12-folder-browser.png)

*On Windows and Linux, Card Pull picks folders with its own browser: drives and shortcuts on the left, folders on the right. Cards are tagged CARD. The Mac uses the standard macOS dialog.*

## The window at a glance

Card Pull is one window: what's loaded on the left, the takes in the middle, and what to do with them on the right. The numbers match the photo below.

1. **Files / Sync / Playback**: the take list, the Sync view for checking conformed files, or Playback for listening with any track soloed or muted.
2. **Import Audio, Add Cards, Find Cards**: load audio. **Search** finds takes by scene, take, folder, unit, note or timecode.
3. **Sidebar**: browse by **Date** or by **Card & Folder**.
4. **File Filter**: show All, Recorder or Transmitters takes (Date view only). **Select All**, **Clear** and **Remove ▾** sit on the right of this row.
5. **Take list**: one row per take, ticked rows are selected.
6. **Convert / Conform**: the settings for what happens to the selected takes.
7. **Save To** and the action button: where results go, and the button that starts the job.
8. **Status bar**: the dropout check's progress and result on the left (with **Re-Scan**), the latest message, the **Log**, and at the far right a job's progress once you've hidden its window. On Windows and Linux it also has **Check for Updates**.

The sun / moon button at the right of the top bar switches between Dark and Daylight. On the Mac, **Help ▸ Card Pull Manual** opens this manual.

![The Card Pull window with its parts numbered](images/01-main-numbered.png)

*Thursday Nov 12 in the Date view: transmitter (TX), recorder (REC) and imported (WAV) takes in timecode order, with four takes ticked for converting.*

## Loading audio

Use **Find Cards** for cards in a card reader, **Add Cards** for a card or folder in a specific place, and **Import Audio** for WAV files that didn't come off a card. Card Pull opens cards read-only, so nothing on them is changed.

| Button | What it loads | Where it looks |
| --- | --- | --- |
| **Find Cards** | Every recorder and transmitter card it can see, plus a recorder's mirror card | Mac: `/Volumes`. Windows: every drive letter. Linux: `/media`, `/run/media` and `/mnt` |
| **Add Cards** | One or more cards you point to | The card itself, its `ZFILES` folder, `ZDIR.ZZZ`, or a transmitter unit folder such as `LAV02` |
| **Import Audio** | WAV / BWF files, or folders of them, up to four folders deep | Anywhere you choose |

- **Transmitter cards** hold one folder per transmitter unit. Each unit appears as its own card, named after the unit (LAV02, BOOM01).
- **Mirror cards** (a recorder's second card of Broadcast WAV files): Find Cards lists their files under the card's name (for example **MIRROR128**), and checks them for RF dropouts like any imported file. They're recorder files like any other: tick them to conform them (Recorder Files stays on **Selected Recorder Takes**), or choose the whole card under **Mirror Card or BWF Folder…**. A Nova's mirror card is always named **Nova_** plus its size (e.g. **Nova_128**), so Card Pull recognizes it by name and lists it first. On Windows, a card goes by its volume label rather than its drive letter.
- **Imported files** appear with a grey **WAV** badge, at their own date and timecode, next to the card takes. You can select them, play them and remove them; Convert and Conform work from cards, so they skip imported files. Each imported file is also checked for RF dropouts (see [RF dropout check](#rf-dropout-check)).

In the Card & Folder view, each folder you imported (or mirror card) has a row of its own, named after it, like a card. If it holds several folders of WAVs, click its arrow to see them.

![The Card & Folder view with a mirror card's row](images/06-card-view.png)

*The Card & Folder view: a recorder card, a transmitter card, and the mirror card MIRROR128 with its day folders, its 12 files listed.*

## Browsing takes

The **Date** view puts every card's takes for a shooting day in one list, sorted by timecode; the **Card & Folder** view shows one card or folder at a time.

**Date view.** Days are grouped by month, newest first; the newest month starts open and the others are collapsed. Each day shows how many recorder (REC), transmitter (TX) and imported (WAV) takes it has. A red number before the counts is how many of that day's takes are selected. Dates come from the timecode user bits recorded with each take, so a take lands on the day it was recorded even when its folder is named for another day. A take without a user-bits date uses its folder's name (for example `111226`), and an imported file without either uses the date stored in the file.

![The Date view sidebar](images/03-sidebar-date.png)

*November is open; Nov 12 has 27 recorder, 9 transmitter and 5 imported takes, and the red 4 shows four of them are selected.*

**Card & Folder view.** Cards start collapsed. Click the arrow to see a card's folders, or click the card itself to list all of its takes. A transmitter card goes by its unit's name (e.g. **LAV02**) and has no arrow, since all its takes are in one folder. The File Filter is hidden here because a card view always shows the whole card.

| Column | Shows |
| --- | --- |
| Source | **REC** recorder take, **TX** transmitter take, **WAV** imported file |
| Start / End | Timecode at the first and last frame (hours are shown for takes over an hour) |
| UBits | The take's user bits, in pairs like timecode (e.g. 11:12:26:00). A recorder usually puts the date there (month, day, year unless it's set otherwise), and Card Pull goes by it for the Date list |
| Scene / Take | Recorder: scene and take, R1/R2 for re-records. Transmitter: unit name and the take number on the card |
| Tracks | Number of tracks; hover a row for their names |
| Transmitter | For recorder takes: which transmitter units recorded at the same time, or “no transmitter” |
| Length | Duration as m:ss, or h:mm:ss |

To widen or narrow a column, drag the right edge of its heading; double-click the edge to put it back. Card Pull remembers the widths. Scene takes whatever room is left, and if the columns add up to more than the window, the list scrolls sideways.

![The take list](images/04-list.png)

*Scene 101's takes with LAV02 coverage. 101 / R1 and R2 are re-records, and the WAV rows are imported copies of the same takes.*

**Selecting.** Click a row to tick or untick it. Shift-click ticks every row between it and the last one you clicked. **Select All** ticks everything in the current list, and **Clear** unticks everything. **Select Dropouts** (there once the dropout check has found some) ticks just the files with dropouts, wherever they are; on the Mac it's also **Edit ▸ Select Files with Dropouts** (⇧⌘D). On the Mac, right-click a day, card or folder to select or deselect all of its takes.

**Removing.** **Remove ▾**, next to Select All and Clear, takes audio out of Card Pull; nothing on a card or disk is deleted.

- **Remove N Selected Files** removes the ticked files from the list. Remove every take of a card and the card goes too.
- **Remove Card …** (one item per loaded card) removes a whole card, and **Remove Imported Audio** removes every imported file.
- On the Mac, **File ▸ Remove All Cards** (⇧⌘⌫) removes every card and imported file at once, and right-clicking a card or folder in the sidebar offers **Remove Card** / **Remove Folder**.

To get a removed card back, use **Find Cards** or **Add Cards** again.

### Edit Info

When a take's info is wrong on the card (a scene typed wrong, a missing take number, user bits set day-first so the date reads 12 Nov instead of 11 Dec), fix it in Card Pull before converting or conforming. Tick the takes, then click **Edit Info…** above the list, right-click one of them and choose **Edit Info…**, or press Ctrl+I (⌘I on the Mac, also **Edit ▸ Edit Info…**).

- **Scene**, **Take**, **Note** and **Circled**, a **Date** (MM/DD/YY, from the user bits) and a name for each track. Fields you leave alone stay as they are. With several takes ticked, a field whose takes differ shows **Mixed**; type in it to give all of them the same value. Clearing a field on purpose clears it.
- **Swap Month and Day** fixes user bits set day-first: each take's month and day are swapped, so takes from different days each keep their own date. It's greyed out (hover it to see why) if a take's swapped user bits wouldn't be a date.
- A new date changes just the date part of the user bits; the rest of each take's user bits stays.
- Edited values have a dot after them in the list (hover for what the card says), circled takes have ◉, and the **Date** view, the **UBits** column and Conform's date matching all use the edited dates.
- **Revert to Card** (in Edit Info and the right-click menu) drops the selected takes' edits.

Edits stay in Card Pull, saved by card and take, so they're still there after you quit or put the card back in. Nothing on a card is changed. Imported files' edits follow the file (by name, size and timecode), even if it's imported again from another folder. Everything Card Pull writes uses the edited info: converted files and their names (with **Name Files by Scene & Take**), sound reports (with a **Circled** column), conformed files and the post report.

![Edit Info for two takes](images/21-edit-info.png)

*Edit Info with two takes of scene 101 ticked. Their take numbers differ, so Take shows Mixed.*

**Ejecting.** When you're done with a card, eject it from Card Pull: hover over the card in the sidebar (Card & Folder view) and click **⏏**, or choose **Eject All Cards** (in **Remove ▾**, and on the Mac in the File menu, ⌘E). Card Pull first takes everything it has from that card out of the list (stopping the dropout check and playback if they're reading from it), then ejects it, and says when it's safe to remove. An imported folder or mirror card on a removable drive has ⏏ too: ejecting it ejects that drive. If something else is still using the card (a Finder or Explorer window, another app), Card Pull says so; close it and eject again. Card Pull only ejects removable cards and drives, never the computer's own disk. On the Mac, right-clicking a card also offers **Eject**.

![Imported files in the take list, two of them ticked](images/17-list-imported.png)

*The Remove menu with two imported files ticked: remove those, or a whole card. The ⚠ beside the WAV badge marks a file with RF dropouts; hover it for the tracks.*

## Converting

Select takes, check the **Convert** tab, and click **Convert N Takes**. The defaults (WAV, poly, 24-bit, keep the sample rate, write a sound report) suit most deliveries.

| Setting | Choices | Notes |
| --- | --- | --- |
| Format | WAV, MP3, AAC | MP3 and AAC take a bitrate (128–320 kbps). They hold one or two tracks, so a take with more becomes one file per track. AAC needs a Mac |
| File Type | Poly, Mono, RF64 | Poly: one file with every track. Mono: one file per track. RF64: poly for files over 4 GB |
| Bit Depth | 16-bit, 24-bit, 32-bit float |  |
| Sample Rate | Keep, 32, 44.1, 48, 48.048 kHz | Transmitter takes (recorded at 32 kHz) become 48 kHz unless you pick another rate |
| Max File Size | No limit (4 GB for WAV), 2 GB, 1 GB, 660 MB | Longer takes are split into parts |
| Timecode | Normal, TC Pullup, TC Pulldown | For pulled-up or pulled-down picture |
| From / To | HH:MM:SS:FF | Convert only takes that fall in this timecode range. Leave both empty for everything |
| Write Sound Report | on / off | A `SoundReport_<folder>.csv` per folder |
| Name Files by Scene & Take | on / off | Name files after scene and take instead of the card's file names |
| Skip Existing Files | on / off | Leaves files already in the output folder alone |

![The Convert panel with More Options open](images/05-convert-panel.png)

*The Convert panel with More Options open. The button counts the selected takes.*

**More Options** adds a TC Offset in milliseconds, **Stamp 47.952/48.048 kHz as 48 kHz**, and **Tracks…** for converting only some tracks.

Card Pull converts several takes at once (one per processor core, up to 8), starting with the longest, so the takes in the log finish out of order. The files are the same as converting one at a time.

While a job runs, a progress window shows the stage and how far along it is, the time left, how many takes are done, the latest take finished, the time elapsed and where the files are going. When Conform converts recorder takes first, it says **Step 1 of 2** or **Step 2 of 2**.

![The progress window during a conform](images/18-progress.png)

*The progress window during a conform: how far along it is and the time left, the latest file finished, the time elapsed and where the files are going.*

- **Stop** cancels the job. Files already written stay.
- **Hide** puts the window away so you can keep working. While the job runs, the **Convert** (or **Conform**) button reads **Show Progress**; click it to open the window again. While the window is hidden, the far right of the status bar shows the job's percentage and time left (for example *Conforming: 50%  8 s left*), then how it ended: green **Convert Complete · 89 Files**, red **Convert Failed** (with the number of files that failed), or **Convert Stopped**. That stays until the next job; click it to open the window again. The status dot stays orange until the job is done. Convert and Conform's other messages are in the progress window and the Log, not the status bar.
- When the job ends, the window says **Finished** or **Stopped** with the result (files written and any failures). **Show in Finder** (**Show Folder** on Windows and Linux) opens the output folder, and **Close** puts the window away.

## Conforming transmitter cards

Conform takes the audio a transmitter recorded onto its own card and lines it up, to the sample, with the recorder's files, so a radio dropout on the recorder can be fixed from the transmitter's clean copy. Load the transmitter cards (Find Cards does this), open the **Conform** tab, pick a mode, and click **Conform**.

| Mode | Makes | Use it when |
| --- | --- | --- |
| **Add as New Tracks** | Each recorder file plus a **TX ‹unit›** track per transmitter | You want the transmitter audio alongside everything else |
| **Transmitters Only** | A new polywav per recorder file (`…_TX.WAV`) holding just the transmitter tracks, at the same timecode | The editor already has the recorder files |
| **Replace a Track** | Each recorder file with one track swapped for its transmitter | A radio track has dropouts and the transmitter copy is clean |
| **Merge Transmitters** | One polywav per stretch of timecode, built from the transmitter cards alone | You didn't roll the recorder, only the transmitters |

![The Conform panel after a run](images/07-conform-panel.png)

*The Conform panel after a run. Add as New Tracks is chosen, and Measured shows MOM matched at 9.4 ms on 101B and 24.4 ms on 101D.*

**Recorder Files** (every mode except Merge) says where the recorder audio comes from:

- **Selected Recorder Takes**: the takes ticked in the list. Takes from a recorder card are converted to poly WAV first (the progress window shows **Step 1 of 2**, converting, then **Step 2 of 2**, conforming); WAV files from a mirror card or an imported folder are conformed as they are.
- **Mirror Card or BWF Folder…**: every WAV in the folder, used as it is. Nothing is written to that folder.
- **Sound Report…**: an existing `SoundReport_….csv` (from a Zaxcom recorder, a Nova, ZaxConvert or Card Pull), with its WAV files in the same folder. If Card Pull can't read the report (another recorder's layout, say) or finds none of the files it lists, it conforms every WAV in the report's folder instead, and says so in the Log.

**Other Recorder** (every mode except Merge) adds a second recorder's poly WAVs, for example a Cantar or a second Nova rolling alongside the main recorder, jammed to the same timecode. Click **Add Folder…** and choose its card or a folder of its files (add more with **Add Another…**; **Remove** drops one). For each recorder file, every WAV of the other recorder that overlaps it, on the same date (user bits) and timecode, is added track by track, after the recorder's own tracks and any transmitter tracks:

- Its tracks keep their names. A name the recorder already uses gets the other recorder's folder or card name added (*Boom* becomes *Boom CANTAR*).
- They're placed by timecode alone, to the sample, and nothing is measured, so they're as close as the two recorders' timecode was. If the other recorder runs at another sample rate, it's converted to the recorder file's.
- If the other recorder rolled twice during one recorder file, both files go on the same tracks.
- Transmitter cards are optional: with only an other recorder, Conform adds just its tracks. **Transmitters Only** makes a `…_TX.WAV` with the transmitter and other-recorder tracks; **Replace a Track** adds the other recorder's tracks after the recorder's.
- The Conform Report lists each one with **Method** *timecode* (and no latency), the post report has a paragraph and an **Other recorders** list, and the Sync view leaves them out.

![Other Recorder in the Conform panel](images/20-other-recorder.png)

*Other Recorder with a second recorder's folder added. Its WAVs are matched to the recorder files by date and timecode.*

**Replace a Track** adds **Track to Replace** (a list of the recorder's track names, or **Matching Track (Automatic)**, which replaces the track that best matches the transmitter). It also adds **Match the Replaced Track's Level**.

![Replace a Track settings](images/08-replace.png)

*Replace a Track: choose Recorder Files first, then the Track to Replace.*

**Measure Latency and Drift** (on by default) places each transmitter take by timecode, then measures the exact delay against the recorder tracks and removes it. It measures two ways, plain cross-correlation and GCC-PHAT (which treats every frequency equally), and uses whichever gives the more consistent result across the take; the report says which. Under **More Options**, an offset in milliseconds is used when a file can't be measured (or always, with measuring off). **Merge Transmitters** places takes by timecode only. With a day selected in the sidebar it merges just that day; otherwise every day.

**File Type** is **Poly** (one WAV with every track) or **Mono** (one WAV per track, `NAME_1.WAV`, `NAME_2.WAV`… each named for its track and marked as one set, for editors that want a file per track). The Sync view and its Apply work the same either way.

Results go in `‹output›/Conformed/‹recorder folder›` (always in your output folder, never next to a sound report or on a card), or `Conformed/Merged_‹date›` for Merge. If Conform can't start (nothing to conform, no transmitter card or other recorder), a window says why. Each run writes a `ConformReport.csv`; Transmitters Only and Merge also write a sound report. It also writes one **post report** for the whole run (see [Post report](#post-report)). After a run, **Measured** in the panel lists each file's matched track and latency.

## Checking sync

The **Sync** view lets you see and hear that a conform lined up: it puts the recorder track and the transmitter audio on top of each other around the loudest moment of a file. Click **Sync** at the top of the window. Files conformed during this session are listed on the left with their latency; **Open Conform Report…** loads an earlier run.

![The Sync view before conform](images/09-sync-before.png)

*101D / 3 before conform: the transmitter's copy (white) arrives 24.4 ms ahead of the recorder's MOM track (blue).*

- **Whole file**: the recorder track from start to end. Click anywhere on it to look there instead; **Loudest Onset** jumps back.
- **Before conform**: the transmitter card's audio at the timecode it stamped. The transmitter card must be loaded.
- **After conform**: the transmitter track in the conformed file.
- **Overlay / Stacked** and **±10 / 25 / 75 ms**: how the two waveforms are drawn, and how far either side of the moment you see.
- **Shift transmitter**: drag the transmitter's waveform left or right, or use the slider, until the waves line up. **Snap to Measured** moves it by the latency conform measured.
- **Apply**: appears once you've shifted the transmitter away from the measured latency. It conforms that one file again with the transmitter at your shift, replacing the conformed file; its rows in the Conform Report are updated and marked *set by hand*. The progress window shows it working.
- **Cross-correlation**: how well the two match at each offset. The red line is the best match, measured with GCC-PHAT to a fraction of a sample; the blue line is where the slider is.
- **▶ Recorder, ▶ Transmitter, ▶ Both**: plays four seconds. **Both** puts the recorder in your left ear and the transmitter in your right, so any offset is audible.

![Shift transmitter snapped to the measured latency](images/10-sync-nudged.png)

*Snap to Measured shifts the transmitter by +24.41 ms, and the two waveforms line up.*

**What latency means.** The transmitter records the mic on its own card, with no radio involved. The recorder's copy of the same mic arrives through the wireless receiver, so it is always a little later. On the Nov 12 cards that delay was 9.4 to 24.4 ms, steady through each transmitter take but different from take to take. Conform measures it for each take and removes it.

![The Sync view after conform, stacked](images/11-sync-after.png)

*After conform, stacked: the TX LAV02 track (red) in the conformed file matches the recorder track (blue) peak for peak.*

## Playback

**Playback** plays a take or WAV file with every track on its own channel strip, so you can solo or mute tracks while it plays. Click **Playback** at the top of the window.

- **The list** on the left shows the takes in the day, card or folder chosen in Files. **Open File…** plays any other WAV, such as a converted or conformed file.
- **Card takes** are turned into a temporary WAV the first time you play them (a second or two; the status reads *Preparing the take for playback…*). Imported and opened files play straight away.
- **▶ Play / ❚❚ Pause** and **■ Stop** run the transport; the space bar plays and pauses. Drag the position bar to move; the timecode beside it follows.
- **Each track's waveform** runs across the whole file, with a white playhead line through all of them. Click anywhere in a waveform to play from there. Dropouts found by the RF dropout check are marked in red.
- **S** solos a track and **M** mutes it, instantly, while it plays. Several tracks can be soloed at once; **Reset** clears them all. The meters show each track's level (grey when it isn't heard).
- Tracks with dropouts list where they are; click a time to jump to a second before it.

Every track is heard in both ears, and the mix level drops a little as more tracks play so the sum doesn't clip.

![Playback with BOOM soloed](images/15-playback.png)

*101 / 1 playing with BOOM soloed: muted tracks' waveforms dim, the dropouts on BOOM and DAD are marked in red, and the white line is where playback is.*

## RF dropout check

When you import WAV files, Card Pull checks every track of each one for RF dropouts: places where a wireless track's audio stops dead (usually digital silence) for 3 ms or more in the middle of sound. Clipping, the very start and end of the file, and tracks that are silent for much of the file don't count. Dropouts closer together than 50 ms count as one.

It checks several files at once (one per processor core, up to six), in the background, so you can keep working. While a file is being checked, its Transmitter column says *checking…*, and the left of the status bar at the bottom shows how far the check has got (*Checking for Dropouts: 38%*) and roughly how long is left. When the check is over, the Log says how many files it checked and how long it took, and the left of the status bar shows a green **Dropout Check Finished** with the number of files checked. It stays there; newer messages appear after it (Convert and Conform's are in the progress window and the Log). The status bar is kept for the dropout check: Convert and Conform show their progress in the progress window. When it finds dropouts:

- a red ⚠ appears beside the file's **WAV** badge (hover for the tracks),
- the Log lists each file with dropouts, and
- **⚠ Dropouts in N Files** appears at the left of the status bar. Click it for the report.
- **Select Dropouts** appears beside Select All: it ticks every file with dropouts (the report's **Select These Files** does the same), for example to conform just those.

**Re-Scan**, beside the result, checks all the imported audio again from the start: use it after replacing files on disk, or to recheck everything together after importing more. Files you import later are checked automatically; Re-Scan isn't needed for them.

Removing files from the list (or **Remove Imported Audio**) stops their check straight away; the rest of the check carries on.

The report lists, for each file and track, how many dropouts there are, their total length and where they are, and what to do:

| The report says | Because | What to do |
| --- | --- | --- |
| **Replace from LAV02** | A loaded transmitter card recorded during this file | **Conform → Replace a Track** with **Matching Track (Automatic)** swaps the track for the transmitter's clean copy |
| **Import the transmitter card** | No transmitter audio is loaded for this time | Load (Find Cards / Add Cards) the card from that track's transmitter, then Replace a Track |

Click a time in the report to hear the dropout in Playback.

![The RF dropout report](images/16-dropouts.png)

*Dropouts on BOOM and DAD in 101 / 1. LAV02 was recording at the time, so the report says to replace the tracks from it.*

## Output files and reports

Your output folder (**Save To**) is a master folder: converts go in **Converted**, a folder per recorder folder, named after the card's folder and take number with a sound report beside them; conforms and their reports go in **Conformed**. Card Pull leaves a small `.cardpull-output` file in the master folder so **Find Cards** never mistakes it for a mirror card. Folders written before version 0.1.20 (`‹folder›_Conformed`) stay where they are.

| Case | Example |
| --- | --- |
| Converted take | `‹output›/Converted/083126/083126002.WAV` (folder `083126`, take 2) |
| Name Files by Scene & Take | `ROOMTONE_T1_083126002.WAV` |
| Mono files | `083126002_1.WAV`, `083126002_2.WAV`, … one per track |
| Split by Max File Size | `083126002_p2.WAV` for the second part |
| MP3 / AAC | `.mp3` / `.m4a` instead of `.WAV` |
| Sound report | `‹output›/Converted/083126/SoundReport_083126.csv` |
| Conformed file (Add, Replace) | `‹output›/Conformed/111226_RELIANT/101_T1_111226_RELIANT003.WAV` |
| Conform, Mono | `…/Conformed/111226_RELIANT/101_T1_111226_RELIANT003_1.WAV`, `_2.WAV`, … one per track |
| Transmitters Only | `…/Conformed/111226_RELIANT/101_T1_111226_RELIANT003_TX.WAV` |
| Merge Transmitters | `‹output›/Conformed/Merged_111226/…` |
| Post report | `‹output›/Conformed/PostReport_111226_RELIANT.pdf` (and `.csv`), `TransmitterWorkflow_111226_RELIANT.pdf` |

**Sound report.** One row per file with file ID, file name, tracks, frame rate, start timecode, user bits, duration, sample rate, scene, take, note and the track names, then **Circled** (Y for takes circled in Edit Info). Otherwise it is laid out like ZaxConvert's.

**ConformReport.csv.** One row per recorder file and transmitter take, showing:

- which recorder track it matched, and the correlation
- latency at the start and end, in ms
- how it was measured: **GCC-PHAT**, **cross-correlation**, or **set by hand** (Apply in the Sync view)
- the transmitter's clock drift in ppm, and the gain applied
- any notes, and the recorder file's full path
- for a Mono conform, the file holding that row's track in OutputFile and the whole set in OutputFiles

The Sync view reads this file.

### Post report

After each Conform, Card Pull writes one report for post production in your output folder, covering every file of the run:

| File | What's in it |
| --- | --- |
| `PostReport_‹folder›.csv` | the header details, the transmitter workflow (if chosen), then a row per file |
| `PostReport_‹folder›.pdf` | the same, laid out to print or send (US Letter, landscape) |
| `TransmitterWorkflow_‹folder›.pdf` | the transmitter workflow on its own |

‹folder› is the folder conformed, or the date when a run covers several folders.

**Configure.** In the Conform panel, **Post Report ▸ Configure…** opens the configurator. Changes save as you make them.

![The Post Report configurator](images/19-post-report.png)

*The configurator: the files to write and the reports to keep on the left, with the header details; the columns on the right, ticked and in order, each marked as a Sound Report or Conform column.*

- **Files:** the CSV, the PDF, the workflow inside the report, and the workflow as its own PDF. **Write a Post Report** turns it all off.
- **Also Keep:** `ConformReport.csv` and the sound reports that Transmitters Only and Merge write. Turned off, ConformReport.csv is kept as a hidden `.ConformReport.csv`, so the Sync view still works.
- **Report Header:** production, sound mixer, phone, email and notes, remembered for the next run.
- **Columns:** tick the columns you want and use the arrows (or drag, on the Mac) to set their order. The *Sound Report* columns are the regular sound report's: FileID, FileName, Tracks, FrameRate, TimeCode, UserBits, Duration, SampleRate, Scene, Take, Note and the track names (Track1, Track2… in the CSV), plus EndTimeCode, BitDepth, Tape and Date. The *Conform* columns come from the conform: the recorder file and its path, the folder, the transmitters, their take numbers, the matched tracks, correlation, latency, drift, gain, method and notes. **Reset to Defaults** keeps your header details.

These columns come from each conformed file's own metadata, so they describe the file as delivered. A recorder file with no transmitter at its timecode is still listed, with a note and no conformed file. With FileID first, the CSV is laid out like a sound report.

**Transmitter workflow.** A write-up for post of what was done: that the transmitters' own recordings (no RF dropouts) were conformed to the production audio and in which mode, how they were lined up (by date and timecode, with each transmitter's latency and clock drift measured against the matching recorder track and removed, so the tracks should not be slipped), where the recorder files came from, the transmitter cards used, each transmitter's latency and drift across the run, and notes such as which recorder files had no transmitter recording.

**Metadata.** WAV files carry Broadcast WAV (bext) and iXML metadata: timecode, user bits, scene, take, tape name, notes, frame rate and track names. Pro Tools, Resolve and other editors read these. The originator is written as **Card Pull**.

## Settings and updates

Card Pull remembers your settings between launches, and updates differently on the Mac than on Windows and Linux.

**Appearance.** Dark is the default, and Daylight is for bright locations. Click the sun or moon button at the right end of the top bar to switch: the sun switches to Daylight, the moon back to Dark. On the Mac, **View ▸ Appearance** also offers System, which follows the Mac's own setting.

![Card Pull in Daylight appearance](images/14-daylight.png)

*The same window in Daylight.*

**Checking for updates.** Card Pull checks GitHub for a newer version each time it opens. If there is one, a pop-up says which version you have and which is new (for example *Card Pull 0.1.6 is available. You have version 0.1.5*), lists what's new, and offers **Update Now** and **Later**. On Windows and Linux the status bar's **Check for Updates** also turns into **Update to 0.1.6**. If you're up to date, or offline, nothing appears. To check yourself: **Card Pull ▸ Check for Updates…** on the Mac, or **Check for Updates** in the status bar on Windows and Linux. No GitHub account is needed.

**Update Now** downloads the new version, swaps it in and reopens Card Pull, all inside the app: no Terminal window, and nothing to drag around. A small window shows the download. If anything goes wrong, your current copy stays as it was.

- **Mac:** the app is replaced wherever it is. If macOS is running Card Pull from a temporary place (opened straight from Downloads), move it to Applications first; if you can't write to its folder, the new version downloads in your browser instead.
- **Windows:** the new version downloads in the background, Card Pull restarts, and the window comes back by itself.
- **Linux:** the AppImage updates the same way. The `.tar.gz` version opens the download in your browser instead.
- Let a convert or conform finish first: updating restarts Card Pull.

Settings are kept across updates.

| Platform | Settings are stored in |
| --- | --- |
| macOS | The app's preferences (`local.cardpull.converter`) |
| Windows | `%APPDATA%\Card Pull` |
| Linux | `~/.config/card-pull` |

On Windows and Linux, closing the window quits Card Pull a few seconds later, unless a job is still running. In that case the job finishes first.

## Troubleshooting and tips

Most problems are a card that isn't where Card Pull looks, or a missing transmitter card; the **Log** in the status bar has the details.

| You see | What to do |
| --- | --- |
| “No Zaxcom cards found” | Check the card is mounted, then use **Add Cards** and pick the card, its `ZFILES` folder or the unit folder |
| The Mac won't open the app | Right-click it and choose **Open**, or allow it under **System Settings → Privacy & Security** |
| A Windows SmartScreen warning | **More info → Run anyway**. Card Pull isn't signed yet |
| “Load a transmitter card to conform.” | Add the transmitter card (Find Cards or Add Cards) |
| “no transmitter audio at this date and timecode” in ConformReport.csv | The transmitter didn't record during that file, or its user-bits date doesn't match the recorder's |
| “Load the LAV02 card to compare before conform.” (Sync) | Load that transmitter card. **After conform** works without it |
| Convert or Conform skips some ticked files | Imported files are skipped: Convert and Conform work from cards |
| Playback says *Preparing the take for playback…* for a while | A long take is being turned into a temporary WAV; it plays when ready. Convert and Conform wait until it's done |
| A dropout is reported where you hear none | Play it in **Playback** (click the time in the report). A deliberate digital mute in the middle of a take also counts |
| A conformed file sounds wrong | Open it in **Sync** and play **▶ Both**. If it was played while conform was still writing it, play it again once the job finishes |
| “Couldn’t check for updates” | Card Pull couldn’t reach GitHub: check your internet connection. You can always download the newest build from the **Releases** page |
| “Move Card Pull to Applications first.” (Mac) | macOS is running it from a temporary place. Drag Card Pull into Applications, open it from there, and update again |

**Tips**

- Select a whole day, not just one card, before converting: the sound report then covers every recorder take of that day.
- Use **Skip Existing Files** to re-run a conversion after adding more takes without redoing the rest.
- The Transmitter column flags recorder takes with **no transmitter** at a glance, before you conform.
- Keep transmitter cards loaded while you check sync, so **Before conform** works.
