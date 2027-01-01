DriftMix 0.1.1 updates four-deck playback, scratching and the song browser on the TORAIZ SP-16.

## Changes since 0.1.0-alpha

- With a single original DDJ-1000 and its standard mapping, the first platter touch can start between display updates. Short cuts keep their attack. The USB output queues less audio and handles late transfers more reliably.
- A quick tap on the large waveform leaves playback alone. Drag or hold to scratch or nudge. Tapping the overview jumps to the point you first touched, even if your finger slips as you lift.
- The deck’s −4 and +4 BEATS buttons and the DDJ-1000 Beat Jump pads keep the song in time across repeated jumps. Near either end of the song, the player jumps only as many whole beats as fit.
- With **SLIP** on, a song also comes back in time after a long loop, scratch or pause, or from a hot cue far away in the song. It can be silent for a moment while the stick is read.
- The version with bootloader has a newer one, launcher 5. With the earlier bootloader, the menu did not come up at some starts with the stick already in. The first time the new menu comes up, it prepares the stick for that. It writes to the unused space before the partition and leaves your files alone. Nothing has to be pressed.
- Pitch bends, tempo changes and key shifts use the revised deck processing. Short key scans compare the bass and upper voices across more of the opening.
- The browser reads unprotected mono and stereo M4A (AAC or Apple Lossless), ADTS AAC, WMA and Ogg (Vorbis or Opus), alongside WAV, AIFF, FLAC and MP3. A raw AAC file can take longer to open for seeking.
- Analysis suggests hot cue 1 on the first audible downbeat and hot cue 2 where the full beat comes in after an intro. It preserves your saved cues.
- Use all sixteen pads for SLICE and SCALE. Pad 5 returns to the original key, including with SHIFT. Plug-in sequencers can follow the playing song.
- The display adds the Cloud Pop theme and a four-bar default. Several mixer effects use less processing time.

Back up the entire stick before updating. Test your songs, audio routing and controller at low volume before a performance. DDJ-1000 USB audio remains experimental.

## Which file do I need?

![Without the new bootloader on your stick, get the version with bootloader. With it, get the one without.](https://raw.githubusercontent.com/hdslave/DriftMix/v0.1.1/docs/manual/images/setup-choose.png)

| Your stick | Get | Then |
| --- | --- | --- |
| New or empty (one FAT32 partition) | `driftmix-0.1.1-with-bootloader.zip` | Unpack it and drag `autoexec.bin`, `package.txt` and `app` to the top of the stick |
| Has DriftOS 0.0.7 or earlier, EMBER16, or another start menu | `driftmix-0.1.1-with-bootloader.zip` | The same. Back up the stick first and keep the old `autoexec.bin`. Do not format it |
| Has the bootloader of DriftMix 0.1.0-alpha | `driftmix-0.1.1-with-bootloader.zip` | Put it in the folder `updates`, unopened. That updates both |
| Already has launcher 5 | `driftmix-0.1.1-without-bootloader.zip` | Put it in the folder `updates`, unopened |

DriftMix is the same in both. Put your songs in a folder named `Tracks` at the top of the stick. **[Every step, with
pictures](https://github.com/hdslave/DriftMix/tree/v0.1.1#run-on-the-sp-16)**

**The first time, switch the SP-16 on and then plug the stick in.** From then on it can stay in when you switch the SP-16 on. If the stock
home screen comes up with the stick in, pull the stick, wait three seconds and put it back in.

`driftmix-0.1.1-docs.zip` has the manual, for the computer. The source archive and the `.sha256` file are for developers and for
checking the downloads.

## What changed if you come from DriftOS 0.0.7 or EMBER16

![Before: loose files and driftos-data. Now: apps, data and updates.](https://raw.githubusercontent.com/hdslave/DriftMix/v0.1.1/docs/manual/images/setup-changes.png)

- **One menu for every program.** DriftOS and EMBER16 used to come with a start menu each. The new bootloader is built on EMBER16's boot
  launcher, with DriftOS's additions, and lists every program on the stick.
- **Your programs stay.** DriftOS 0.0.7 and EMBER16 keep their files, settings and projects, and appear in the new menu.
- **Updates go in `updates`.** Put a new ZIP there, unopened, and start the SP-16. The bootloader checks it first and keeps the old version
  until the new one is complete.
- **To go back,** copy your old `autoexec.bin` to the top of the stick again.

## Not tried with real equipment yet

- The finished 0.1.1 files on an SP-16, DriftMix and launcher 5 alike. They passed their tests on a computer and in emulation. 0.1.0-alpha
  and earlier builds of launcher 5 ran on a real one.
- A DDJ-1000 over a USB hub (experimental)
- PRO DJ LINK with real players and mixers

Something does not work? [Open an issue](https://github.com/hdslave/DriftMix/issues) with the version, what you did, and the file
`data/bootmenu/log.txt` from your stick.

## Credits

The bootloader combines EMBER16's boot launcher (Copyright (C) 2026 the EMBER16 authors, AGPL-3.0), parts of the freesp16 boot menu
(GPL-3.0-or-later) and DriftOS's additions (AGPL-3.0). Its source is in
[`boot/`](https://github.com/hdslave/sp16-bootloader/tree/00a494fd56707c8860f0a62c1ceb3257d2e569b6). DriftMix is based on
[DriftOS](https://github.com/hdslave/DriftOS). [All sources and licenses](https://github.com/hdslave/DriftMix/blob/v0.1.1/THIRD_PARTY.md)
