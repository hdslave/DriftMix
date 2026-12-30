DriftMix turns the Pioneer DJ TORAIZ SP-16 into a four-deck DJ player and mixer. It runs from a USB stick, and nothing is installed on the
SP-16 itself. This is its first public version, and also the first public version of the new bootloader that DriftMix, DriftOS and EMBER16
share.

**This is an alpha.** Try everything you plan to use on your own SP-16 before you play in public, and keep a backup of your stick.

## Which file do I need?

![Without the new bootloader on your stick, get the version with bootloader. With it, get the one without.](https://raw.githubusercontent.com/hdslave/DriftMix/v0.1.0-alpha/docs/manual/images/setup-choose.png)

| Your stick | Get | Then |
| --- | --- | --- |
| New or empty (FAT32) | `driftmix-0.1.0-alpha-with-bootloader.zip` | Unpack it and drag `autoexec.bin`, `package.txt` and `app` to the top of the stick |
| Has DriftOS 0.0.7 or earlier, EMBER16, or another start menu | `driftmix-0.1.0-alpha-with-bootloader.zip` | The same. Back up the stick first and keep the old `autoexec.bin`. Do not format it |
| Already has the new bootloader | `driftmix-0.1.0-alpha-without-bootloader.zip` | Put it in the folder `updates`, unopened |

DriftMix is the same in both. Put your songs in a folder named `Tracks` at the top of the stick. **[Every step, with
pictures](https://github.com/hdslave/DriftMix/tree/v0.1.0-alpha#run-on-the-sp-16)**

`driftmix-0.1.0-alpha-docs.zip` has the manual, for the computer. The source archive and the `.sha256` file are for developers and for
checking the downloads.

## What changed if you come from DriftOS 0.0.7 or EMBER16

![Before: loose files and driftos-data. Now: apps, data and updates.](https://raw.githubusercontent.com/hdslave/DriftMix/v0.1.0-alpha/docs/manual/images/setup-changes.png)

- **One menu for every program.** DriftOS and EMBER16 used to come with a start menu each. The new bootloader is built on EMBER16's boot
  launcher, with DriftOS's additions, and lists every program on the stick.
- **Your programs stay.** DriftOS 0.0.7 and EMBER16 keep their files, settings and projects, and appear in the new menu.
- **Updates go in `updates`.** Put a new ZIP there, unopened, and start the SP-16. The bootloader checks it first and keeps the old version
  until the new one is complete.
- **To go back,** copy your old `autoexec.bin` to the top of the stick again.

## What is in DriftMix

- Four decks that play WAV, AIFF, FLAC and MP3 from the stick, with waveforms, beat grids, key, loops, slip and sixteen hot cues each
- A mixer with EQ, filter, insert effects, sends, a crossfader and headphone cueing, for its own mix or an external mixer
- Sync between the decks, with MIDI clock, Ableton Link and PRO DJ LINK
- Saved sets, performance pads, a step sequencer and a sample player beside the decks

## Not tried with real equipment yet

- A DDJ-1000 over a USB hub (experimental)
- PRO DJ LINK with real players and mixers

Something does not work? [Open an issue](https://github.com/hdslave/DriftMix/issues) with the version, what you did, and the file
`data/bootmenu/log.txt` from your stick.

## Credits

The bootloader combines EMBER16's boot launcher (Copyright (C) 2026 the EMBER16 authors, AGPL-3.0), parts of the freesp16 boot menu
(GPL-3.0-or-later) and DriftOS's additions (AGPL-3.0). Its source is in
[`boot/`](https://github.com/hdslave/DriftMix/tree/v0.1.0-alpha/boot). DriftMix is based on
[DriftOS](https://github.com/hdslave/DriftOS). [All sources and licenses](https://github.com/hdslave/DriftMix/blob/v0.1.0-alpha/THIRD_PARTY.md)
