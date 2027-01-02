DriftMix 0.1.2 brings **Foundry**, **Anvil** and **Slink** to both downloads for the TORAIZ SP-16.

## Changes since 0.1.1

- **Play drums from the step keys.** Select a drum in Foundry and tap a step to add or remove just that drum. Other hits on the step stay put. Both ZIPs include Foundry 0.8.0-sp16.5, Anvil 0.11.12 and Slink 0.9.34.
- **Keep the same count when changing decks.** Start the drums or a synced song first. When the leader stops, the next playing deck keeps the tempo, bar and beat. A strip’s STOP takes effect even when it arrives with PLAY in the same audio block.
- **Choose how songs join.** Under **DJ SETTINGS → DECKS → MIDI SEQUENCER → SYNC START**, choose **BAR** to match the bar and beat with QUANTIZE on, or **BEAT** for the nearest beat.
- **Find the next track.** Sort by **PLAYS** or use **HARMONIC FILTER → SELECTED DECK** to find songs that fit. The browser remembers measurements and play counts, scrolls long titles and saves a new song’s tags and duration together.
- **Song analysis** keeps finished waveforms visible while it checks the beat grid. Downbeat cues and key detection have been revised.
- **Audio** updates cover DDJ-1000 USB transfers, sample conversion, and recovery in Plate Reverb and Compressor after an invalid sample.

Back up the entire stick before updating. Test your songs, audio routing and controller at low volume before a performance. DDJ-1000 USB audio remains experimental.

## Which file do I need?

![Without the new bootloader on your stick, get the version with bootloader. With it, get the one without.](https://raw.githubusercontent.com/hdslave/DriftMix/v0.1.2/docs/manual/images/setup-choose.png)

| Your stick | Get | Then |
| --- | --- | --- |
| New or empty (one FAT32 partition) | `driftmix-0.1.2-with-bootloader.zip` | Unpack it and copy `autoexec.bin`, `package.txt`, `app` and `plugins` to the top of the empty stick |
| Has DriftOS 0.0.7 or earlier, EMBER16, or another start menu | `driftmix-0.1.2-with-bootloader.zip` | Back up the stick. Copy only `autoexec.bin` to the top, then put the unopened ZIP in `updates`. Create that folder if needed |
| Has the bootloader of DriftMix 0.1.0-alpha | `driftmix-0.1.2-with-bootloader.zip` | Put it in the folder `updates`, unopened. That updates both |
| Already has launcher 5 (DriftMix 0.1.1 or DriftOS 0.0.8 and later) | `driftmix-0.1.2-without-bootloader.zip` | Put it in the folder `updates`, unopened |

**Never replace the Plugins folder on a stick in use.** DriftOS and DriftMix share it. The launcher updates known older builds, keeps custom builds and respects instruments you removed after installation.

Put your songs in a folder named `Tracks` at the top of the stick. **[Every step, with
pictures](https://github.com/hdslave/DriftMix/tree/v0.1.2#run-on-the-sp-16)**

**The first time, switch the SP-16 on and then plug the stick in.** From then on it can stay in when you switch the SP-16 on. If the stock
home screen comes up with the stick in, pull the stick, wait three seconds and put it back in.

`driftmix-0.1.2-docs.zip` has the manual and plug-in guides for your computer. The source archive and the `.sha256` file are for developers and for
checking the downloads.

## What changed if you come from DriftOS 0.0.7 or EMBER16

![Before: loose files and driftos-data. Now: apps, data and updates.](https://raw.githubusercontent.com/hdslave/DriftMix/v0.1.2/docs/manual/images/setup-changes.png)

- **One menu for every program.** DriftOS and EMBER16 used to come with a start menu each. The new bootloader is built on EMBER16's boot
  launcher, with DriftOS's additions, and lists every program on the stick.
- **Your programs stay.** DriftOS 0.0.7 and EMBER16 keep their files, settings and projects, and appear in the new menu.
- **Updates go in `updates`.** Put a new ZIP there, unopened, and start the SP-16. The bootloader checks it first and keeps the old version
  until the new one is complete.
- **To go back,** copy your old `autoexec.bin` to the top of the stick again.

## Hardware checks still open

- First boot, power-off and four-deck playback of 0.1.2 on a physical SP-16
- A DDJ-1000 over a USB hub (experimental)
- PRO DJ LINK with real players and mixers

Something does not work? [Open an issue](https://github.com/hdslave/DriftMix/issues) with the version, what you did, and the file
`data/bootmenu/log.txt` from your stick.

## Credits

The bootloader combines EMBER16's boot launcher (Copyright (C) 2026 the EMBER16 authors, AGPL-3.0), parts of the freesp16 boot menu
(GPL-3.0-or-later) and DriftOS's additions (AGPL-3.0). Its source is in
[`boot/`](https://github.com/PimpMySP16/sp16-bootloader/tree/00a494fd56707c8860f0a62c1ceb3257d2e569b6). DriftMix is based on
[DriftOS](https://github.com/hdslave/DriftOS). [All sources and licenses](https://github.com/hdslave/DriftMix/blob/v0.1.2/THIRD_PARTY.md)
