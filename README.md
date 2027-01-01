# DriftMix

DriftMix is a four-deck DJ application for the TORAIZ SP-16. It branches from [DriftOS](https://github.com/hdslave/DriftOS/commit/3dd33a7ece871b69d619fc15d7bdf4464eb430f2).
Before playing live with DriftMix 0.1.1, check your songs, controller and audio outputs on your SP-16.

[![DriftMix HOME with four decks in the themes DRIFTOS, SP-16 CLASSIC, DARK, LIGHT, NOIR and CLOUD POP](.github/screenshots/home-themes.gif)](docs/manual/images/home.png)

[View the four-deck HOME screen in SP-16 CLASSIC](docs/manual/images/home.png)

The [user manual](docs/manual/Manual.md) explains every page with pictures. It is also a [PDF](docs/manual/DriftMix%20User%20Manual.pdf).

## Run on the SP-16

DriftMix runs from a USB flash drive, called the stick here. Nothing is installed on the SP-16 itself. Take the stick out, switch the
unit on, and the stock software starts as before. You need a computer (Windows, Mac or Linux) and a stick formatted as **FAT32**.

### Choose your download

There are two versions on the [releases page](https://github.com/hdslave/DriftMix/releases). DriftMix itself is the same in both.
Builds from this branch include **Anvil**, **Foundry** and **Slink**. The 0.1.1 downloads have no bundled instruments.
The **bootloader** is the file `autoexec.bin`. It shows the menu in which you choose a program.

![Without the new bootloader on your stick, get the version with bootloader. With it, get the one without.](docs/manual/images/setup-choose.png)

| Your stick | Get | Then |
| --- | --- | --- |
| New or empty | `driftmix-<version>-with-bootloader.zip` | [Prepare it](#prepare-a-new-stick), then [install with bootloader](#install-with-bootloader) |
| Has DriftOS 0.0.7 or earlier, EMBER16, or another start menu | `driftmix-<version>-with-bootloader.zip` | [Install with bootloader](#install-with-bootloader). **Do not format it** |
| Has the bootloader of DriftMix 0.1.0-alpha | `driftmix-<version>-with-bootloader.zip` | Put it in the folder `updates`, unopened. That updates both. **Do not format it** |
| Already has the new bootloader | `driftmix-<version>-without-bootloader.zip` | [Install without bootloader](#install-without-bootloader). **Do not format it** |

**Which bootloader do I have?** The new one shows **Choose a program** at the top, and its last row is **Settings**. The stick then has
the folders `apps` and `updates` too. If you are not sure, take the version with bootloader. It includes the menu needed for future updates.

The file that ends in `-docs.zip` has the manual, for the computer. **Source code** and `-source.tar.gz` are for developers.

### Prepare a new stick

Skip this for a stick that is in use. **Formatting erases everything on the drive**, so check twice that you chose the right one. A
drive of 32 GB or less is easiest, because some versions of Windows do not offer FAT32 for bigger ones. The stick has to have
[one partition](#check-that-the-stick-has-one-partition).

- **Windows:** In File Explorer open **This PC**, right-click the stick and choose **Format**. Set **File system** to **FAT32** (not
  exFAT or NTFS), leave **Quick Format** on and press **Start**.
- **Mac:** Open **Disk Utility** and choose **View › Show All Devices**. Select the stick's top line in the sidebar and click **Erase**.
  Set **Scheme** to **Master Boot Record**, not GUID Partition Map, and **Format** to **MS-DOS (FAT)**, then click **Erase**.
- **Linux:** Open **Disks**, select the stick and choose **Format Partition** with the type **For use with Windows (FAT)**.

### Install with bootloader

1. **Is the stick in use? Copy all of it to a folder on your computer first.** Do not format a stick that is in use. Keep the old
   `autoexec.bin` from this copy: with it you can go back to your earlier menu.
2. Unpack `driftmix-<version>-with-bootloader.zip` on the computer and open the folder until you see `autoexec.bin`.
3. **Empty stick** — drag `autoexec.bin`, `package.txt`, `app` and `plugins` to the top of the stick. Older ZIPs may have only the first three.
   **Stick in use** — copy only `autoexec.bin` to the top, then put the unopened ZIP in the folder `updates`. Create it if needed.
   **Never replace the Plugins folder.** Finder can erase your own instruments when it replaces a folder.
4. Make a folder named `Tracks` at the top of the stick if needed. Copy your songs into it.
5. Eject the stick on the computer. Then [start the SP-16 with it](#start-the-sp-16).

![The four items go to the top of a new stick.](docs/manual/images/setup-with.png)

### Install without bootloader

This is also how you update DriftMix later, and how you add other programs.

1. Copy the whole stick to a folder on your computer as a backup. Do not format it.
2. Put `driftmix-<version>-without-bootloader.zip` in the folder `updates` on the stick, as it is. **Do not unpack it.** If Safari has
   unpacked it, use the folder it made.
3. Make a folder named `Tracks` at the top of the stick, if it is not there yet, and copy your songs into it.
4. Eject the stick on the computer. Then [start the SP-16 with it](#start-the-sp-16).

![The unopened ZIP goes in the folder updates on the stick.](docs/manual/images/setup-without.png)

### Start the SP-16

1. Turn your speakers down. Switch the SP-16 on **without the stick** and wait for the stock home screen.
2. Insert the stick into the SP-16's USB-A port. The bootloader checks every file and installs DriftMix. Leave the stick in.
3. The menu opens. Turn **SELECT** to **DriftMix** and press it, or touch its row.
4. Open **DJ SETTINGS → INFO** and check that the version matches your download.

| It installs DriftMix | Then you choose a program |
| --- | --- |
| ![The bootloader's screen "Setting up DriftMix 0.1.1" with a full bar](.github/screenshots/launcher/driftmix-setup.png) | ![The menu "Choose a program" with DriftMix, DriftOS, EMBER16, the Pioneer DJ software and Settings](docs/manual/images/setup-menu.png) |

*The version numbers on your stick can be newer.*

- **What starts by itself:** With DriftMix alone on the stick, it starts after 8 seconds. With more programs the menu waits the first
  time. Later the one you used last starts after 8 seconds. Turn or press any control to stop the countdown, or change this in
  **Settings**, the last row.
- **Next time** you can leave the stick in and switch the SP-16 on. The menu prepared the stick for that when it came up the first time.
  If the stock home screen comes up all the same, pull the stick, wait three seconds and put it back in.
- **Back to the menu:** Hold **SHIFT + BACK** for 2 seconds. **BACK** twice then starts the stock software.
- **Switch off:** Save your set, use the rear **POWER** switch and wait until the unit is off before you take the stick out. Keep the
  stick in for as long as DriftMix runs.

### What changed with the new bootloader

Up to DriftOS 0.0.7, DriftOS and EMBER16 each came with a start menu of their own, and you copied an update over the old files. The new
bootloader is one menu for all of them. It is built on EMBER16's boot launcher, with DriftOS's additions, and starts DriftMix, DriftOS and
EMBER16 from the same stick.

![Before: loose files and driftos-data. Now: apps, data and updates.](docs/manual/images/setup-changes.png)

| | Before | Now |
| --- | --- | --- |
| **Programs** | Loose at the top of the stick | Each in its own folder in `apps` |
| **Settings** | `driftos-data` and similar folders | `data`, one folder for each program. No update touches it |
| **Updates** | Unpack the ZIP and copy it over the old files | Put the unopened ZIP in `updates` and start the SP-16 |
| **Several programs** | Whichever you copied last decided which menu you had | One menu with every program on the stick |
| **A failed update** | You had to copy the files again | The old version stays until the new one is checked and complete |

**What happens to the programs on your stick?**

- **DriftOS 0.0.7** stays where it is, with its settings, projects and plug-ins, and appears in the new menu.
- **EMBER16** stays in `apps/sp16app` and keeps its settings. If its `bootmenu.conf` is on the stick, EMBER16 may still be the one that
  starts by itself. Change that in **Settings**. To add EMBER16 later, put its ZIP in `updates`.
- **Back to your earlier menu:** Copy the old `autoexec.bin` from your backup to the top of the stick. An older menu does not know
  `updates`, and may not list DriftMix.

```text
USB stick/
├── autoexec.bin            the bootloader
├── apps/                   every program, one folder each: driftmix, driftos, sp16app (EMBER16)
├── data/                   their settings
├── updates/                put new ZIPs here
├── Tracks/                 your songs for DriftMix
├── Plugins/                instruments shared with DriftOS
└── PIONEER DJ SAMPLER/     the stock software's projects and samples
```

A folder that is not needed yet is not there. You only ever put things in `updates`, `Tracks` and `PIONEER DJ SAMPLER`.

### Check that the stick has one partition

A stick can have two partitions although your computer shows only one drive. The SP-16 can then open the wrong one, and the menu comes
up at some starts and not at others. A Mac makes such a stick with **GUID Partition Map**: it adds a small, hidden partition. **Format**
in Windows leaves that one where it is.

| | One partition looks like this | If there are more |
| --- | --- | --- |
| **Windows** | Right-click the Start button and open **Disk Management**. The stick's row has one block | Use a program that formats the whole stick, such as the free [Rufus](https://rufus.ie): **Non bootable**, **MBR** and **FAT32** |
| **Mac** | In **Disk Utility** choose **View › Show All Devices** and select the stick's top line. **Partition Map** says **Master Boot Record** | [Format it](#prepare-a-new-stick) |
| **Linux** | `lsblk` shows one line under the stick | In **Disks** choose **Format Disk** with **MBR / DOS**, then add one partition of the type **FAT** |

This erases the whole stick too. Copy everything off it first, and back onto it afterwards.

### If it does not start

| What you see | What to do |
| --- | --- |
| The stock software stays on the screen | `autoexec.bin` must be at the top of the stick, with exactly that name, and the stick must be FAT32. Windows can show the name as `autoexec`. Take the stick out, wait for the stock home screen and insert it again |
| The menu comes up at some starts, and at others the stock software stays | Pull the stick, wait three seconds and put it back in. With the bootloader of 0.1.0-alpha, put the version with bootloader in `updates`. Then [check that the stick has one partition](#check-that-the-stick-has-one-partition) |
| Your old menu comes up | The old `autoexec.bin` is still there. Copy the one from the version with bootloader over it |
| The menu has no DriftMix row | The bottom line says why. Copy the files again, or put the ZIP in `updates` |
| The ZIP is still in `updates` | The menu says why: a damaged download, or no room. If it says nothing about the ZIP, the stick has an older menu. Use the version with bootloader |
| DriftMix returns to the menu | The bottom line says why |
| The menu asks you to repair the stick | Copy your files off it, then check or format it on the computer |

Still stuck? [Report it](https://github.com/hdslave/DriftMix/issues) with the file `data/bootmenu/log.txt` from your stick. If there is
no such file, the SP-16 never read `autoexec.bin`: try another stick.

## Play a set

1. On **HOME**, tap **LOAD** on a deck or tap an empty player number at the top. Pick a local song. Repeat for up to four independent players. The header shows the song title beside its cover. If a song has no artwork, its title gets the full space up to **LOAD**. Select a deck to scroll a long title. Turn off **DJ SETTINGS → DISPLAY → SCROLL NAMES** to keep titles still. Each card also shows its assigned side or output pair, song overview, beat lights, remaining song time, playback BPM and stereo level. The last 30 seconds turn amber.
2. In **PLAY** pad mode, press pads **1–4** to play or pause the corresponding decks. The top **1–4** keys and the HOME and MIXER strips show each loaded deck’s state. Green **▶** means playing, **Ⅱ** means paused or stopped, and amber **▶** marks cueing or buffering. Tap the waveform or a loaded player number in the top row to open the large player. The four numbered keys switch players without stopping the music. The physical **PLAY** starts or resumes the selected deck. Press it again to keep playing. **STOP** exits a loop and returns just that deck to its cue point, or the beginning if no cue was set. The panel lights and status arrow follow the selected player. Empty decks and live inputs ignore both keys. Tap the selected card’s title for the deck menu.
3. In the player, hold **CUE** to preview from the cue point. Press play during the preview to keep it running. Tap **HOT CUES** to switch the loop keys to sixteen cue slots. Tap one to store or recall it. Hold **SHIFT** while tapping to clear it. A quick tap on the large wave leaves playback alone. Drag about 16 screen pixels or hold for 0.16 seconds to engage **SCRATCH** or **NUDGE**. On the song overview, a tap seeks to the first point touched. Slide to adjust the target before lifting. **−4 BEATS** and **+4 BEATS** jump a bar on the analysed grid. Hold **SHIFT** to move 16 beats. Jump buttons wait for a grid.
4. Use the header to reach **BPM**, **CLOCK** and **HP / LINK CUE**. The circular arrows beside the settings gear open **SYNC I/O**. Preset controls replace the deck, sync and settings keys while editing a preset. **CLOCK** shows the source and warns if sync is lost.
5. On **HOME**, tap anywhere on a fader to set that channel’s level immediately. Drag to ride the level. Tap a channel’s **FX** to edit its insert chain. The knobs on HOME, MIXER and both wave views control **Volume · EQ Low · EQ Mid · EQ High · Tempo · Master**. Hold **SHIFT** for **Pan · Send A · Send B · Return A · Return B · Headphones**. On the project and settings screens, SHIFT knobs 4 and 5 select the send tap and return routing.
6. Cue a deck before bringing it in. Lower the deck fader, press **HP CUE** next to **FILTER** on its strip, then play. **HP CUE** can sum several decks with a line input or a [LINK CUE](#link-cue) preview. Drag the blend or turn the selector from cue to master. **SPLIT** puts mono cue on the left and mono master on the right. **CLEAR CUE** restores the normal headphones. The deck cue taps precede inserts, mute, crossfade and level. Local browser previews play only in headphones.
7. Tap **XFADER** between **EXT** and **MASTER** at the bottom of HOME. The crossfader starts centered. Move left to hear **A · decks 1 and 2** or right to hear **B · decks 3 and 4**. New patterns follow deck numbers even if the physical layout changes. Tap a deck to change its side for that pattern. Existing assignments stay as saved. To change an alternating setup, tap decks 2 and 3 once each and save the set. **FULL CENTRE** keeps both sides at unity in the middle. **EQUAL POWER** brings each side to about −3 dB there. **CUT** opens each side in 4% of travel. Use the group high-pass filters and resonance, assign the touch strip or use **AUTO** over 1, 2, 4 or 8 pattern lengths. The screen shows the duration in beats for the playing grid, then the beats left. A manual move takes over. Bypass the crossfader for independent level rides.

To swap a channel, select it with **TRACK** and a pad, then tap the plug icon at the bottom left of HOME and choose **DECK**, **PLUGIN** or **SAMPLE**. Pause a playing deck first and disconnect any input routed to that channel. Use **PICK** for a plug-in or **LOAD** for a sample. Tap **EDIT PLUGIN** or **EDIT SAMPLE** in the waveform area to open the track menu. Tap **SEQ** on the bottom panel to edit the selected channel’s steps. Returning to **DECK** recalls the assigned song. Source changes clear that channel’s motion lanes and returning to a deck trims the insert chain to three devices. Undo restores the change.

Muted decks turn grey on HOME, MIXER and both waveform views. Their controls remain available and the playheads keep moving during playback.

On HOME and MIXER, **XY** beside **A** or **B** glows green for a held deck pad and amber for a held **MASTER XY** assignment. A split green and amber badge means both are held. The light follows individual tracks and crossfader groups. **FULL MIX** affects the whole output and leaves the individual indicators off unless a deck’s own pad is held.

Tap the square crosshair beside **MASTER** on HOME to open **MASTER XY** with its previous routing and bypass state. Choose an output, either crossfader side or any combination of channels 1–4. With **MARBLE** and **HOLD** on, gravity **OFF** lets a throw slow to a stop over the release time while the effect stays on. **ZERO** lets it keep moving.

Tap **SEQ** beside the plug icon to open **MIDI SEQ** for the selected deck. DriftMix preserves older arrangement data in project files and ignores it during playback.

### Channel EQ

The **LOW**, **MID** and **HIGH** indicators above **HP CUE** and **FILTER** show the EQ on every channel. The center mark is flat. Color to the left shows a cut and color to the right shows a boost. Knobs 2–4 shape the selected channel in 0.5 dB steps from −15 to +15 dB. LOW and HIGH are shelves at 200 Hz and 4 kHz. MID is centered at 1 kHz. Turn toward flat and the knob catches at **0 dB**, even in a fast sweep. Pause briefly or keep turning to go through the center. Each move eases in and out over about 10 ms. Once all three bands reach 0 dB the EQ passes the audio through unchanged. The EQ follows inserts and feeds both sends and the fader. The dry headphone cue stays independent. Each channel saves its EQ with the project and keeps all its insert slots.

### Performance pads

With **one active DDJ-1000 controller input**, the SP-16 follows the mixer from left to right, **3 · 1 · 2 · 4**. The header, mixer, four stacked waveforms and channel assignments follow that order. The first four pads and their lights follow it in TRACK, PLAY and MUTE. SLICE and SCALE keep the cue and pitch positions below. Deck colours, songs, routing and saved crossfader sides stay with their deck numbers.

If the controller input disappears, DriftMix returns to **1 · 2 · 3 · 4**. Reconnection restores mixer order. Lift a held pad or screen touch to finish a pending change. Audio selection and jog graphics are independent.

| Mode | Pads | With SHIFT |
| --- | --- | --- |
| TRACK | Select the channel without triggering or stopping it. | Select the channel. |
| PLAY | Toggle the matching deck or trigger its instrument or sample. | Pause the deck or stop the note. |
| MUTE | Toggle mute on that channel. Tap MUTE to stay in this mode or hold MUTE while tapping pads to return to the previous mode on release. | Mute the other mixer channels. Repeat to unmute all four. |
| SLICE | All sixteen pads store or recall the selected player's hot cues, 1 to 16. On a sample they play its slices. | Clear that cue. |
| SCALE | All sixteen pads set the selected player's key, one semitone a pad. Pad 5 is the original pitch: pads 1 to 4 are −4 to −1, and pads 6 to 16 are +1 to +11. On an instrument or sample they play its scale. | The other way around pad 5: pads 1 to 4 are +4 to +1, and pads 6 to 16 are −1 to −11. |

Pitch changes leave playback tempo alone. Choose another player with the numbered keys in the header. The touchscreen gives access to the same sixteen hot cue slots. Pads 5–16 work in SLICE and SCALE. In the other modes they stay dark and cannot trigger or select tracks. The separate sixteen step keys remain available for sequencing. Spare storage slots preserve project and network indexing. Keep DriftOS project originals separate and save DJ sets under new names.

### Stacked waves

The stacked waveform icon beside the XY crosshair on **HOME** shows which layout will open. It starts with **4 WAVES**. Tap **2 WAVES** in the waveform view to switch to a pair, or **4 WAVES** to return. HOME remembers the last layout for the session. Hold **SHIFT** and tap the wave button on HOME to open the other layout directly. Each row scrolls under the same centre line. The long ticks mark beat one. Choose **4**, **8** or **16 BEATS** to change how much you see across every row. The spacing follows each song’s grid, so a player that drifts goes visibly out of step. Songs without a grid scroll at their native scale.

Tap a deck name to select its knobs or tap its waveform to open the full player. In **2 WAVES**, **PAIR** cycles through all six pairs, starting with 1+2. Hold **SHIFT** to go backwards. Try 1+3 for opposite sides of the default crossfader. The lower strip shows the whole song. **LOOP 4** starts a four-beat loop and **EXIT** releases it. Switching views or pairs leaves audio, headphone cues and crossfader assignments alone. Check all four play lights above the waves before bringing up the master.

## Touch controls for STOCK effects

In DEVICE CHAIN, choose an effect under **STOCK**. Drag the graph left or right for X and up or down for Y. The arrows above the encoder readouts show which two controls move. On DELAY, tap TONE. Drag the dot sideways for high cut, or swipe the DRY and WET bars vertically for mix. On COMPRESSOR, tap TIMING and drag A or R sideways to adjust attack or release on its own. On LO-FI, drag left on CRUSH for wider steps and down for fewer levels. The faint line shows the original test wave. Tap FILTER for cutoff and resonance. Turn a hardware knob or swipe one readout vertically for individual edits. On MULTI MODE FILTER and 2 BAND EQ you can grab the points directly. On 2 BAND EQ the Q slider follows the last band you tapped or grabbed. Slide it sideways to adjust Q without moving the band. The B1 and B2 menus select the filter types.

## Finding the first beat

Load a song and let the waveform finish, or use **ANALYZE** in BROWSE before loading it. Open **HOT CUES** to try the numbered markers on the wave.

- **1** marks the first audible downbeat on the automatic four-beat grid. It skips leading silence.
- **2** marks where the full beat enters after an intro. DriftMix looks for a stronger bass pulse or a new backbeat over the kick that lasts at least two bars. If the beat starts immediately or the change is unclear, this slot can stay empty.

These are starting points. Check them in headphones. Hold **SHIFT** and tap a cue to clear it, then tap the empty slot to set your own. Analysis leaves your main cue, occupied slots and cleared defaults alone. A saved project keeps its own cues.

## Correcting beat one

Tap **SET 1** above the four beat lights on the large player as you hear the first beat of a bar. It marks the closest detected beat. You can also pause and position the playhead before tapping. Hold **SHIFT** and tap **RESET 1** to restore the automatic count. The bar lines, player lights and sync use the same correction. It follows that song on reload and on other decks playing the same file. The tempo, cue points and sound file stay unchanged. Check the count in headphones before engaging sync. DriftMix refreshes older grids in the background the next time you load each song and keeps your saved cues.

## Looping and Slip

Each player opens on its loop controls. **LOOPS** brings them back from **HOT CUES**. The lit buttons and highlighted waveform range show which loop is running.

- Tap **LOOP IN** at the start, then **LOOP OUT** at the end. Leave **QUANTIZE** on to snap both to the song grid. Turn it off for free timing. Manual loops also work before analysis finishes.
- With a beat grid, select **1**, **2**, **4**, **8**, **16** or **32 BEATS**. **HALVE** also reaches half a beat and shorter repeats. **DOUBLE** lengthens the loop. If a seek left the previous beat outside the decoded audio, a new quantized auto loop starts on the next beat so playback can continue. The start stays fixed when you change the length or the analyser refines the grid. A shorter loop folds the playing position into the new length.
- **SYNC** keeps auto loops and straight playback on the same clock. To line up again after a nudge, switch **SYNC** off and back on. Manual IN and OUT points keep their original timing.
- **EXIT** continues from the audible position. **RELOOP** plays again from the last loop start. Seeking out, cueing or scratching leaves loop playback. Each loaded player remembers its own last loop until replaced.
- Enable **SLIP** before a loop. A second marker keeps moving with the music. **EXIT** returns there. Slip also works when resuming a paused song, releasing a scratch or letting go of a held on-screen hot cue. Turn Slip off to keep the current position.
- A loop must fit in half the decoded window, about 23.8 seconds at 44.1 kHz or 10.9 seconds at 96 kHz, and stay within the song. The shortest length is 1/64 second. Loops hold their start in the existing window. A distant reloop or a slip return beyond the buffered audio can require a disk seek. The hidden playhead stops at the end of the file.

## DJ settings

Tap the gear for **DJ SETTINGS**. The top row opens **HP / LINK CUE**, **CROSSFADER**, **IN 1-2** and **SYNC I/O**. The six mixer knobs stay available on the settings hub, its eight main pages and the Project screen. **BACK** returns to the tile you used.

Tap a value or push the selector to edit it. Use the arrows or turn the selector, then tap the value or push again to save. **BACK** cancels an edit. Use **PREV** and **NEXT** to page through longer lists. Clock source and load lock take effect on confirmation. **PADS & STRIP** starts with a guide to the four active pads.

In **DJ SETTINGS → PADS & STRIP → TOUCH STRIP**, turn **FOLLOW SELECTED DECK** on to keep **SEARCH** or **JOG** as you change decks. Lift your finger before using the new deck. PITCH, REPEAT, SCRATCH and USER also target the selected deck. Assigning the strip to the crossfader or XY still takes priority. With follow off (the default), SEARCH and JOG stay on their assigned deck and **STRIP ACTS ON** and **REPEAT PRIORITY** return to their saved settings.

In **DJ SETTINGS → PADS & STRIP**, **SHIFT LATCH** defaults to **OFF**. Turn it **ON** to press **SHIFT** once for shifted controls and again to return to normal. DriftMix remembers the setting and starts each session with Shift inactive. Computer keyboard Shift remains momentary.

The pads light in the stock SP-16's colors (measured on the stock firmware for tristantinus's EMBER16). **PAD PALETTE**, in **DJ SETTINGS → PADS & STRIP**, changes that: **STOCK** is the default, **SOFT** has the paler colors of earlier builds and **AMBER** lights every pad in one color, where the selected pad is the bright one. The screen keeps its theme's colors.

In SLICE mode, each stored hot cue lights its pad in the color it has on the screen: 1–4 are red, gold, blue and purple. A pad without a cue stays dark. Set **HOT CUE PAD COLOR** to **DECK COLOR** to light them all in the deck's color instead. **SLICE PAD COLOR** does the same for the slices of a channel set to **SAMPLE**, which use the deck's color unless you choose **PER SLICE**.

**PROJECT** recalls or saves a set. **SAVE AS PACKAGE** collects its audio. **SONG DATA** manages cached analysis. Scene import, export and copy are under **SCENE TOOLS**. The inherited offline sampler renderer is unavailable for DJ sets.

## Loading music

You can keep scrolling, selecting songs or opening another folder while the browser reads storage. Large folders show filenames first. Durations, artwork and song details fill in as you browse. Reads run in small batches and slow down during playback. DriftMix indexes music folders in the background when playback is idle. It keeps recent listings in memory and saves the index in `System/Songs/Index` beside your settings. When you reopen BROWSE it checks for changes to the folders and files. A damaged listing is rebuilt from the drive. Browsing still works if DriftMix cannot save the index.

Tap **BROWSE** on an empty deck or **LOAD** on any song deck. Turn knob 1 to choose **LOAD DECK**. It skips sample, plug-in and live input channels. To load a sample, use **LOAD** on a sample strip. The header shows **LOAD SAMPLE** and knob 1 changes to **LOAD TO**. The song list shows full durations. Drag the song list for fine scrolling or flick it to coast. Touching a moving list stops the flick. Scrolling and selecting are silent. Highlight a song, then tap the play triangle on **PREVIEW**. Tap the pause bars to hold your place. Tap play again to resume. Selecting a different song or leaving the browser ends the preview. In **FILES**, choose an audio file and use the **PREVIEW** play/pause button. To load a song in BROWSE, tap the highlighted song again or push the selector. **LINK SEND** keeps those actions in preview mode. Hold **SHIFT** when activating the song to load it.

Tap **SEARCH** or turn knob 2 clockwise to open the keyboard. Enter part of a filename and press **SEARCH** or push the selector. Search ignores letter case and uses the saved folder index, including nested folders on USB. Tap **SEARCH** again to edit the query. Turn knob 2 back, press **BACK** or choose **FOLDERS** on the keyboard to return to the same folder.

**PLAYS**, between **KEY** and the track length, shows the saved play count. A green **PLAYED** label means the song has played since you started DriftMix. The tick still identifies the loaded song. Each deck counts a song once when playback starts after loading it. Preview, holding CUE and resuming after a pause add nothing. Deleting a song’s record in **SONG DATA** also clears its play count.

Tap **SORT** or turn knob 3 to order songs by **PLAYS**, **BPM** or **KEY** in either direction. FILES offers the same choices. Keys use Camelot order (1A, 1B through 12A, 12B). For example, A minor displays as **8A** and C major as **8B**. Folders stay first and unknown values come last.

Use **PREVIEW SEEK** on knob 6 to choose a starting point. Each click moves 2.5% of the song. Hold **SHIFT** for 0.2% steps. While stopped or paused, turn the knob and press **PREVIEW** when ready. During preview, rapid turns produce one jump when you stop turning. Selecting a different song resets the start. Seeking never moves a loaded deck.

Select a song and tap **ANALYZE** for a full pass without loading a deck. The whole button fills from left to right and shows **CANCEL** with the percentage while the scan runs. The song’s row shows **ANALYZING** or **SCAN PAUSED** even when you select a different song. Scroll, sort, load a deck or open the mixer at any time. Return to BROWSE and tap **CANCEL** to stop the scan. DriftMix stops headphone preview and grays out the preview button until analysis finishes or you cancel. Press **PREVIEW** to listen again. The fill pauses while live playback needs the reader. Both preview and analysis read audio in chunks of up to 32 KiB and give deck refills priority. Repeated seeks reuse the last MP3’s seek table in RAM after checking the song identity. If playback stays busy, preview stops trying after about three quarters of a second. Press **PREVIEW** to retry. DriftMix saves the waveform, beat grid, BPM, key and [detected cue points](#finding-the-first-beat) with the song data. BROWSE and FILES read the BPM and key back after a restart, even if you renamed or moved the song. Existing cues, the marked first beat and the original file stay intact. Preview reads the song without writing any files. Analysis skips unchanged results and checks for room to save before writing. Wait for the scan to finish or cancel it before using **USB STOP**. Embedded BPM and key tags keep priority in BROWSE.

Select a loaded deck with knob 1. Tap **HARMONIC FILTER** above knob 4 and choose **SELECTED DECK**. The filter follows the original key of the song on that deck, even when you search or browse another folder. Changing decks or loading another song updates the reference. **CHECKING** means the key is pending. Folders remain accessible and songs without a key stay hidden while filtering. Turn knob 4 to pick a fixed key or choose **SHOW ALL SONGS** to clear the filter.

DriftMix reads embedded BPM and key tags first. It accepts note names, Camelot and Open Key notation. For a song in **8A**, audition **8A**, **8B**, **7A** or **9A** as possible matches. Check the transition in headphones, especially after a pitch change. The browser shows the original file’s key.

A **~** marks a background estimate. A dash means there is no confident result yet. For common MP3s the browser listens in mono at half rate. It finishes early when successive tempo and key readings agree. If the intro is ambiguous, it can check a later section of a long song. It analyzes at most 24 seconds in total. A drum intro, silence or a tempo change can give an uncertain or missing result. BROWSE checks the selected song and visible rows first, then works through the list when you sort. **SCAN PAUSED** means a refill, a preview read or high audio load has priority. BROWSE closes the file and saves one song’s progress in memory. It resumes automatically when playback has room. If you choose another song for analysis or change the file, the interrupted scan starts fresh next time. In FILES, choose **FINISH SONG SORT** to retry an interrupted folder sort. The selection follows the song when analysis finishes. DriftMix saves successful estimates for next time. It leaves the audio files and deck grids unchanged. A completed deck scan saves the waveform and beat grid. If the waveform is missing or damaged, loading the song rebuilds it.

**DJ SETTINGS → DECKS → LOCK PLAYING DECKS** defaults to **ON**. Preview stays available while locked. Pause the destination before replacing or ejecting its song. **FILE ACTIONS → EJECT SONG** clears just that deck and keeps the file. If you turn the lock off, a load can interrupt live playback. Use knob 5 to adjust the headphone preview level. Local previews stay out of master, deck outputs and resampling. DriftMix preserves existing master routing preferences, including the preview destination saved by older builds. That saved destination has no effect on headphone preview. If no headphone output is available, they stay silent. When USB headphones share a pair with MAIN, MAIN takes priority. Choose a separate pair for the headphones. **LINK SEND** explicitly targets the linked mixer’s headphone cue.

DriftMix reads WAV, AIFF, FLAC and MP3, plus unprotected mono and stereo songs in these formats.

| File | Audio |
| --- | --- |
| .m4a | AAC or Apple Lossless (ALAC) |
| .aac | AAC with ADTS headers |
| .wma | Windows Media Audio in ASF |
| .ogg, .oga, .opus | Vorbis or Opus in Ogg |

The extra formats use the [bundled FFmpeg libraries](THIRD_PARTY.md) for local files. The build needs GNU Make as well as CMake and Ninja. Playback works without a separate FFmpeg installation. Raw AAC needs a pass over the frame headers on load to support seeking. A preview from the beginning and the short browser scan skip that pass. DRM-protected files are unsupported.

Use local stereo files at 44.1 kHz for the first hardware test. An MP3 may be read through once on a loader to make its seek index. The deck can play while the waveform and beat grid fill in. Let a song finish analysing ahead of a set so its waveform and grid can be recalled. A prepared cue can start from RAM while playback catches up. A long seek to an uncached position may need to buffer. Check it in headphones first.

The four rolling audio windows use 32 MiB combined. Main and hot cue heads add about 2.86 MiB combined. This excludes analysis, the waveform, decoders, device chains and the rest of the program. New loads check the reported free memory against the 96 MiB system reserve and a per-load allowance. Before switching songs, DriftMix decodes the opening block on a worker. It limits how much data a decoder can read looking for a frame and how much memory it can request at once. An unsuccessful browser load leaves the old player in place. Damage found later in a song may stop that deck.

## Audio routing

Each deck has an insert chain. Tap **FX** on a deck or **MASTER** on HOME, then choose **SEND A** or **SEND B**. Each has four device slots and its own return level. A supports pre- or post-fader gain. B follows the fader. Both follow the crossfader.

Tap **MASTER** to edit the four effects on the summed mix. Older projects keep slots 5 and 6 in the file with their processing disabled. Tap **MASTER METER** beside the four slots to check levels, stereo image, tuning or spectrum. On **LEVELS**, turn the selector or knob 1 to choose MAIN OUT, DriftNet, any of the four channels or EXT IN 1–2. Hold **SHIFT** and turn knob 6 to change the loudness target. **BACK** returns to the chain. Leave room for peaks when blending several full-level songs.

| Mixer mode | OUT 1–2 | OUT 3–4 | OUT 5–6 | OUT 7–8 |
| --- | --- | --- | --- | --- |
| Internal | Stereo master | Silent | Silent | Silent |
| External | Deck 1 | Deck 2 | Deck 3 | Deck 4 |

Lower levels before switching. Tap the gear to open **DJ SETTINGS → AUDIO**, then tap **MIXER MODE** to switch the current scene between **INTERNAL** and **EXTERNAL**. External pairs carry the individual decks after inserts, crossfade, pan and fader. For an external mixer, bypass **XFADER** and set deck levels as needed. The four pairs exclude the shared effects returns and master processing. The internal master remains available for headphone blending and network monitoring.

### Analog filter

Tap **FILTER** on one or more strips, then press **ACTIVE** on the SP-16 to hear the selection. An outline means assigned with the filter bypassed. A solid button means active. One deck feeds the analog filter after its inserts. In **INTERNAL**, several selected decks share the same stereo filter after their faders and crossfader. Leave headroom for the sum. Headphone cues and the other decks stay separate. A track XY selection must include the whole group to process its return.

Tap **FILTER** again to remove a deck. Removing the last deck switches the filter off. The next press of **ACTIVE** filters the master in **INTERNAL** or OUT 1–2 in **EXTERNAL**. Select at most one deck before switching to **EXTERNAL** so each pair remains independent.

### Stereo line input

On HOME, tap **EXT** to open **IN 1-2**. The button lights when routed and shows a stereo meter in **5 THRU**. Start with levels down. **CUE IN 1-2** previews the stereo pair in headphones even when the input is off. It replaces any other input preview and keeps the deck cues.

- Choose **DECK 1** through **DECK 4** to pause that player and feed IN 1–2 through its inserts, fader, sends and crossfader side. In EXTERNAL mode it uses that deck’s physical pair. The song stays loaded. Select **OFF**, then press play to resume it.
- **5 THRU** keeps all four players and sends IN 1–2 through a separate three-slot **DEVICE CHAIN** into the internal master. This strip has its own level and mute and bypasses the crossfader. Turn the selector for fine level changes. The input has no song player or pad.
- **OFF** disconnects the live feed. Choose it before switching from 5 THRU to EXTERNAL, where all four stereo outputs are occupied. The route starts off when opening a project. The fifth strip’s devices are stored in the scene.

## Link Cue

PRO DJ LINK and Link Cue need no router. With one, the SP-16 asks it for an address. On a plain switch or a direct cable it takes a 169.254.x.x address of its own after about ten seconds, as players do, and returns it when both are off. An address the SP-16 already has stays as it is.

Open **HP / LINK CUE** in the header or **SYNC I/O → LINK CUE**. Choose one direction at a time.

| Headphones connected to | Select on DriftMix | Audio source |
| --- | --- | --- |
| DJM-900NXS2 or compatible mixer | **LINK SEND → BROWSE** | A file or section in the SP-16 browser |
| SP-16 | **LINK CUE** | A compatible player’s waveform preview |

[Pioneer DJ lists the DJM-900NXS2 for Touch Preview](https://www.pioneerdj.com/en/news/2020/cdj-3000-professional-dj-multi-player/). DriftMix interoperability still needs a physical test. Both use the documented [PRO DJ LINK Touch Audio protocol](https://djl-analysis.deepsymmetry.org/djl-analysis/touch_audio.html) on a wired IPv4 subnet. Keep the MIDI service enabled. Tempo sync is independent. Both directions are experimental until tested on the SP-16 with compatible players and mixers.

### Hear a linked player on the SP-16

1. Connect the SP-16 and a Touch Audio player such as a CDJ-3000 to the same wired IPv4 subnet. Use one mixer on the link. Leave the MIDI service enabled and keep your preferred tempo source.
2. Start with headphones low. Open **HP / LINK CUE**, tap **LINK CUE** and allow a few seconds for **LINK READY**. Move the blend toward **CUE**.
3. On the linked player, touch the waveform of a highlighted track in Browse to audition it before loading. Touch the overview of the playing track to check another section. **PLAYER n / PREVIEW** identifies the incoming audio. The most recent player takes over. Release the waveform to finish.
4. Tap **LINK CUE** again to keep just the selected deck cues, or **CLEAR CUE** to return to normal monitoring. Selecting a line input also turns Link Cue off.

The preview follows the headphone level, blend and **SPLIT**. It takes no deck and stays out of master, sends and physical deck outputs. The optional DriftNet phones pair (37–38) mirrors headphone audio, including the preview.

**WAITING FOR LINK PLAYER** means DriftMix has yet to see a compatible source. Beat sync alone is insufficient. The player handles browsing and seeking. DriftMix receives unencrypted stereo Touch Audio on UDP 50004 and uses UDP 50000–50002 for discovery and sync. Selecting **LINK CUE** starts mixer announcements and preview timing. **ANOTHER MIXER ON LINK** suspends them until the other mixer leaves. For **LINK CUE UNAVAILABLE**, check the phones output and UDP ports, then toggle **LINK CUE** to retry.

### Hear the SP-16 browser on a linked mixer

1. Connect a compatible mixer on the same subnet. Plug headphones into that mixer, lower the level and enable its **LINK CUE**.
2. On DriftMix choose **HP / LINK CUE → LINK SEND**. Allow a few seconds for **SEND READY**. DriftMix uses an available player number from 1 to 6. **WAITING FOR LINK MIXER** means no mixer has been discovered. **WAITING FOR MIXER CLOCK** means it has been seen but has yet to send usable preview timing. **NO FREE LINK PLAYER** means all numbers are occupied. **ENABLE LINK CUE ON MIXER** means the mixer has muted preview audio.
3. Tap **BROWSE**, select a song, then tap **PREVIEW**. While LINK SEND is active, tapping the selected row again or pushing the selector also auditions it. Hold **SHIFT** and tap the selected song only when you want to load that deck. **SENDING AS PLAYER** means the mixer has elected that player number. Check audibility at the mixer. Use **PREVIEW VOLUME** and the mixer's headphone level.
4. Tap the **TAP TO SEEK** strip to start a preview at that percentage of the song. Each section lasts up to 30 seconds. Tap **PREVIEW** again, move to a different song or leave the browser to stop. Selecting another song stays silent until you request a preview.
5. Use the on-screen back arrow to return to the cue page. Tap **LINK SEND** again to restore normal browser routing. After a timing interruption, player-number change or takeover, tap a file again to start a fresh preview. **CLEAR CUE** also clears deck cues.

Only preview audio is sent. Decks, master and headphone mixes stay local to this feature. Without a listening mixer the preview stays silent. Use a trusted, isolated network. Protected sessions are unsupported.

## DDJ-1000 over a USB hub (experimental)

Use the **original DDJ-1000** with **one USB connection**. Keep both power adapters connected. With the equipment off, connect the upstream cable of a self-powered high-speed USB 2.0 data hub to the top SP-16 USB-A socket. Use a hub that does not feed power upstream. Put the launch stick in downstream port 1 and use a standard USB-A to USB-B data cable from port 2 to the DDJ socket marked **USB A**. Leave the DDJ socket marked USB B and the SP-16 rear USB port free. The manuals exclude hubs from normal support. Check boot and song loading with the stick alone on the hub before adding the controller. Keep the hub powered and the stick connected until shutdown.

1. Set all four DDJ input selectors to **USB A**. Set DriftMix MIXER to **INTERNAL**. This mixes the four decks, sends and master effects in DriftMix. Leave the line inputs disconnected and start with master and headphone levels down.
2. Check the additional port under **SYNC I/O → MIDI PORTS**, with **IN** enabled. Under **SYNC I/O → MIDI SETUP → CONTROLLERS**, check for **DDJ-1000**. For an unfamiliar port name, choose **CONTROLLER** and the **DDJ-1000** profile on that port only. **INSTRUMENT** disables the mapping.
3. Watch **DECK INPUT** while pressing PLAY, CUE and pads on layers 1/3 and 2/4. The count advances for recognised deck commands, including with empty players. A mixer move alone should leave it unchanged. Use the SP-16 browser to load songs.
4. In **DJ SETTINGS → AUDIO → AUDIO DEVICE → AUDIO INTERFACE**, select **DDJ-1000 USB (TEST)** and press the selector to commit. This is a separate setting from the mixer mode. Repeat after each launch. To stop the stream, select **INTERNAL** here.
5. Allow about a second for **PRIMING DDJ AUDIO**. Look for **RUNNING** at 44.1 kHz with four outputs and **MAIN 1/2 · PHONES 3/4**. The SP-16 stays the master clock for the engine. The DDJ receives a copy of the stereo mix and an independent headphone feed. USB channel assignments are fixed for this profile.
6. Keep the DDJ master and headphone controls at minimum and the headphones off your ears. Move the SP-16 MAIN control above its mute position. It can unmute the USB master at full digital level and also affects cue level. Bring up listening levels gradually at the DDJ. Test one deck quietly through the DDJ master. On a second playing deck, lower its fader and enable its channel CUE. Set **HP CUE** to cue only and listen at the DDJ headphones. Verify that the second deck stays out of the master. Then check four decks while loading another song from the stick. Stop on distortion, a storage error or rising DROPS. Lower levels and return AUDIO INTERFACE to INTERNAL before normal shutdown.

This test uses the existing kernel's USB device API, with one DDJ on the high-speed bus. It needs access to the USB device node and an unclaimed audio interface. It never detaches a kernel driver. If the first open fails, AUDIO INTERFACE returns to INTERNAL. Lower levels before trying again. After a successful open, USB audio can resume automatically. Select INTERNAL to cancel it. **RUNNING** confirms software activity. Check actual sound at both outputs separately.

The [Linux transport measurements](https://github.com/ntamas94/pioneered-by-ntamas/blob/main/ddj1000-linux/audio/DRIVER.md) and [Linux sound configuration](https://github.com/ntamas94/pioneered-by-ntamas/tree/main/ddj1000-linux) describe six packed 24-bit playback channels. DriftMix leaves 5/6 silent. This setup cannot give each of the four DDJ strips its own independent stereo return. The DDJ input stream supplies clock feedback only. Hardware validation is pending.

If you see **Use one DDJ USB port**, stop and lower the levels. Two enabled DDJ controller inputs suspend deck control. Use only the USB A connection for the next startup. Pioneer [describes the USB output pairs](https://community.pioneerdj.com/hc/en-us/community/posts/22977309422105-Pioneer-DDJ-1000-Questions) as master, booth and phones. Connecting a second port has no documented way to address four individual mixer strips.

Move continuous controls through the matching on-screen setting to take control. After switching sync off, pick up tempo again. If the deck is outside ±10%, use DriftMix to bring it back in range first.

| DDJ control | DriftMix action |
| --- | --- |
| PLAY, CUE | Toggle the addressed deck, return to cue or preview while held |
| HOT CUE, both pages | Set an empty cue or play a stored cue. **Shift pad clears a stored cue** |
| IN, OUT, 4 BEAT LOOP/EXIT, SHIFT + 4 BEAT | Mark a loop, start a four-beat loop on a grid, exit or reloop |
| QUANTIZE, SLIP, BEAT SYNC | Toggle the corresponding deck setting. Sync follows DriftMix's tempo source |
| TEMPO, jog top, rim | Pick up the current tempo within ±10% with sync off. Scratch on touch, bend with the rim. Jog sensitivity is provisional |
| Browser selectors, BACK, VIEW | Turn or confirm the current SP-16 selection, go back, open the browser for the selected track |
| Beat Jump, Beat Loop, Keyboard and Key Shift | Jump on a grid, loop by length, play from cue at a new pitch or shift pitch in place. KEY RESET returns to zero |
| Pad FX 1 and 2 | Hold to use an idle Beat processor. Release to restore the strip |
| Channel faders and headphone CUE | INTERNAL with USB A selected. Move each fader through its current level. Channel CUE selects pre-fader monitoring |
| TRIM, HI, MID, LOW | Pick up each knob at noon. Trim runs from mute through unity to +6 dB. The EQ offers ±15 dB at 100 Hz, 1 kHz and 8 kHz |
| SOUND COLOR FX and COLOR | Select DUB ECHO, PITCH, NOISE or FILTER. Press again to turn it off. Pick up each deck's COLOR knob at noon. FILTER sweeps low-pass to the left and high-pass to the right |
| BEAT FX selector, CH SELECT, BEAT arrows | Select the effect and CH 1–4. The arrows change the division from 1/16 to 4 beats. Starts on ECHO at 1/2 beat. Timed effects follow project BPM, with a four-second delay limit |
| LEVEL/DEPTH and ON/OFF | Starts dry and off. Turn LEVEL/DEPTH down, press ON/OFF once and raise the knob slowly. MIC and SAMPLER disable software Beat FX |
| HEADPHONES MIXING | INTERNAL. Move through the current HP CUE balance between cue and master. Split mono stays under SP-16 control |
| Crossfader | INTERNAL. Pick up the current position, initially the center. Uses the A/B groups, enable setting and curve in DriftMix |
| Channel meters | INTERNAL with USB A selected. Post-fader peaks from DriftMix, updated at most 20 times per second |
| Buttons, pads and jog displays | State lights, stored cue pads, elapsed time, platter and cue position, sync and grid-based BPM |

Watch **DDJ MIXER** under CONTROLLERS for pickup and the last change. Move the effect and channel selectors away and back to report their positions. The hardware may send no initial values. The channel path is live trim → live EQ → Color → channel Beat FX → cue tap → existing inserts → saved deck EQ → fader. The DDJ knobs leave the saved deck EQ and insert slots alone.

Live strip settings follow the physical strips across deck layers and scenes in the same INTERNAL project. Switching to LINE or USB B holds that strip's trim (including mute), EQ and Color, ignores knob movement and turns off Beat FX targeted at that strip. Return to USB A and pick up each control independently. Changing projects, selecting EXTERNAL or changing away from the DDJ profile or role clears the live strip settings.

If **DECK INPUT** shows **MIDI DROPS**, the MIDI parser reported damage or the queue overflowed. DriftMix discards the affected batch, releases jog holds, preview CUE and momentary Pad FX, and keeps the mix and loaded songs. Pick up the controls at their held positions. The next deck action replaces the warning. **MIDI INPUT LOST** means the MIDI connection failed. **MIDI RETRY** means the port could not reopen yet. DriftMix tries again on the next scan. USB audio has its own status and recovery controls.

If the DDJ is unplugged, **DISCONNECTED** and **MIX HELD** appear under CONTROLLERS. DriftMix keeps the live mix in memory. It releases the jogs and momentary preview CUE, while latched headphone cue selections stay in place. If two DDJ inputs are present, control pauses until only one remains. Reconnect a single controller with the same MIDI name, even if its slot changed. If the new slot has **IN** disabled, the mix stays held until you enable **IN** under MIDI PORTS. DriftMix cannot distinguish two units with the same port name. A different deck controller name starts a fresh mix.

Turn each moved control slowly through its held position. **DDJ MIXER** shows **TURN LEFT**, **TURN RIGHT** or **PICK UP CENTER** for trim, EQ, Color and Beat FX depth. For muted trim, turn fully left first. Match the channel and effect selectors to the active Beat FX, or switch the effect off. If prompted, return the strip to USB A. The faders, tempo and headphone balance follow their current DriftMix values.

A single damaged USB clock packet uses an estimated frame count. A missed output packet is counted and skipped so later sound stays on time. Two bad packets in one transfer or faults in consecutive transfers in the same direction trigger stream recovery. A device loss still stops the stream immediately.

**USB audio returns automatically** if the DDJ stream was opened this session and **DDJ-1000 USB (TEST)** is still selected. DriftMix waits for a single compatible interface. A quick reconnect waits out the four-second interval from the loss. Once the clock is ready and the buffer has filled, **FADING IN** brings master and headphones from silence to the current mix together over one second. Audio can return before MIDI pickup. The DDJ's physical level knobs still set the listening level. Keep them low when reconnecting.

Select **INTERNAL** or another AUDIO INTERFACE to cancel automatic return. Three failed restarts while the DDJ stays listed return the selection to INTERNAL. Check the connection and lower levels before selecting the DDJ again. To clear the held mix separately, lower levels and change the DDJ's ROLE to INSTRUMENT. This can restore unity gain.

**MASTER** uses the DDJ's own Beat FX when DDJ-1000 USB (TEST) is selected. DriftMix shows **MASTER FX / DDJ** and bypasses its own master Beat FX to avoid doubling. With another audio output, DriftMix processes MASTER before the master fader. Turn Beat FX off before changing the audio output or target. The [Mixxx hardware notes](https://github.com/mixxxdj/mixxx/wiki/Ddj-1000#differences-between-midi-mode-and-hid-mode) describe limitations of the DDJ's Beat display and button. Use the DriftMix readout for software effects. Verify the hardware master effect separately at low level.

DriftMix has its own versions of the fourteen Beat positions. LOW CUT ECHO, ECHO, MULTI TAP DELAY and SPIRAL use filtered, plain, tapped and stereo feedback. REVERB and PHASER use the DriftMix processors. TRANS chops the signal. JET, FLANGER and the two MOBIUS positions sweep a short delay. For PITCH the arrows change the interval, for REVERB they change decay. ROLL repeats the captured slice and SLIP ROLL refreshes it every second slice. Hard stop clears captured audio. NOISE follows the source level. When you engage PITCH, the unshifted signal plays for about 41 ms while the delay fills, then fades into the shifted signal over one block.

All four decks can use trim, three-band EQ and individual COLOR amounts together. The strips share one Color type. Channel Beat FX processes one selected deck at a time. For an SP-16 performance check, launch with `audio_diagnostics=1`, play four decks, move every EQ band and COLOR knob off center, select a Color type and enable Beat FX on a channel with some depth. On exit, look for `DDJ four decks` in the log. The report covers only 64-frame callbacks meeting those conditions. Check elapsed time, caller CPU, consecutive periods over 1.451 ms, MAIN errors and USB drops together. Caller CPU excludes the helper and the USB thread. Repeat with diagnostics off. Hardware timing is still unverified.

The [DDJ-1000 MIDI message list](https://downloads.support.alphatheta.com/software_info/dj-controllers/DDJ-1000/DDJ-1000_MIDI_Message_List_E1.pdf) defines the messages. Use DriftMix for the crossfader group assignments. The profile leaves master and headphone volume controls alone. Check **JOG DISPLAY** under CONTROLLERS. Expect MIDI readouts on a normal hub connection. **MIDI / NO HID** means the display interface was unavailable. **MIDI / HID IDLE** means the last open succeeded without an active graphics session. The experimental **HID / GRAPHICS** path draws a 600-column song overview and beat grid only if the DDJ is already in performance mode and the kernel exposes its HID interface. DriftMix cannot activate that mode on a standalone cold plug. See the [control, lamp and display inventory](docs/DDJ-1000.md) for pad layouts, limitations and hardware checks. The SRT model is unsupported. The [selector behaviour reported by Mixxx](https://github.com/mixxxdj/mixxx/wiki/Ddj-1000) and the hub itself need a physical check.

### Four-deck reliability

Run the `[ddj-audio]` cases in `tests_driftmix` when changing the mixer, deck engine or USB audio path. The stress case keeps four players, all four saved deck EQs, four Color processors, pre-fader cue and a channel Beat effect active while sweeping all twelve live EQ bands every audio block. The tests also cover moving one or two knobs at performance speed. Check for silent gaps, invalid samples, lost cue isolation, playback drops and ring overflows. Keep the automated sweep even when normal use moves fewer controls.

For live qualification on an SP-16, compare the same four-song set with diagnostics on and off. Include sustained knob sweeps, browsing and replacing a stopped deck while the others play. Investigate consecutive late callbacks, shrinking output queues, missed wakes or USB errors before treating the build as ready to perform. Host tests and ARM instruction counts alone cannot establish that a live set will play uninterrupted.

## Sync and MIDI

DriftMix defaults to **4 BARS**. The four blue markers under **BPM / CLOCK** and the blue BAR keys count bars 1–4, then start again. To use all eight bars, choose **DJ SETTINGS → DECKS → MIDI SEQUENCER → BAR MODE → 8 BARS**. The green position lamps then show bars 1–4 and the blue keys show bars 5–8. DriftMix remembers your choice. Switching to four bars keeps steps 65–128 stored for when you switch back. At reduced panel brightness only the current lamp lights. Pattern and length editing retain their own lamp feedback. The clock keeps counting through deck loops and while the sequencer is stopped.

With **INTERNAL** selected, the first source sets the count. Start the drum pattern first and synced songs follow its bar and beat. Start a song with **SYNC** and a beat grid first and the sequencer starts at that song’s bar, beat and fraction of a beat, keeping the project BPM. Later starts and loop wraps leave the count running. If you stop or pause the leader, the next eligible deck in play order takes over at the same BPM, bar and beat. A song with **SYNC** off keeps its own speed and position, so its beats can drift from the clock. If a plug-in pattern is running when the last song stops, the sequencer keeps the current BPM and bar count through rests and loop points. The next synced song joins that count. When two plug-in patterns are playing, select one and press **STOP**. The other keeps the same BPM, bar and beat. Press **PLAY** on the stopped strip to rejoin the current step. Stopping the last plug-in or pressing **SHIFT + STOP** from any deck stops the sequencer. The first song still playing takes over at the same BPM, bar and beat. The saved project tempo returns once playback ends. With no plug-in pattern running, a sequencer started by a song stops with the last song. Holding **CUE** alone leaves it stopped. After stopping or pausing just the sequencer, **SHIFT + PLAY** rejoins the running synced song without moving it.

Choose **DJ SETTINGS → DECKS → MIDI SEQUENCER → SYNC START** for a synced song joining a running **INTERNAL** clock. DriftMix remembers the setting for all decks.

- **BAR** (default) with **QUANTIZE** on moves the incoming song to the nearest matching position in the four-bar count. In **8 BARS** it matches all eight bars. If the drums are halfway through beat two of bar three, the song joins there as soon as its audio is ready. The saved cue stays put. A short song or beat loop may only have room to match the beat.
- **BEAT** starts immediately on the nearest beat, even on a different bar. Turning **QUANTIZE** off also gives this response. External clocks keep their existing timing.

The setting affects the next start. Check **SET 1** on each song if the downbeats disagree.

On a plug-in deck, a compatible instrument page can read and edit the pattern's steps. Open **Foundry** and tap a drum.
The step keys show that drum in its own colour, with the playing step in white. Tap a step key to add or remove
that drum. The other drums on that step keep playing. **BAR** changes the bar on view. Close Foundry for the whole
kit. Older plug-ins keep the whole-track view.

To play a plug-in along with a song at its own speed, choose **INTERNAL** and leave the song’s **SYNC** off. Tap **SYNC** beside **FX** on the plug-in strip on HOME or MIXER, or on the plug-in row in either wave view. **SYNC ARMED** waits for a playing song with a beat grid. **SYNC DECK 2**, for example, means deck 2 is leading. You can join mid-song. The first song sets the plug-in’s tempo and beat position. Use its own pattern mode if it has one, or enter steps in **MIDI SEQ**.

Arm each plug-in strip you want to hear. The first eligible song leads until it pauses or stops, even when you arm plug-in **SYNC** after starting several songs. For simultaneous starts the lower deck number leads. A later synced song follows the running clock. For example, if a 126 BPM song hands over to a 120 BPM song with **SYNC** off, the drums keep playing at 126 and the song stays at 120. When only the armed plug-ins are running the sequencer, turning off the last plug-in’s **SYNC** stops their sequence and restores the saved project tempo. A song playing with **SYNC** off keeps playing independently. The switches reset when you open a set.

On **HOME**, tap the circular arrows beside the settings gear to open **SYNC I/O**. You can also tap **CLOCK** in the header. Select the tempo source, then turn **SYNC** on for each deck that should follow it. With the internal clock, hold **SHIFT** and tap **BPM** to copy a deck’s current playback tempo into the project. Beat sync needs a usable song grid. Check the grid and phase in headphones.

- **INTERNAL** uses the project tempo. **MIDI CLOCK** follows the port selected in **SYNC SETUP**. Enable incoming clock in **MIDI SETUP**. Choose whether a clock loss holds the last tempo or stops transport.
- **PRO DJ LINK** follows a tempo master over Ethernet. Choose **AUTO** or player 1–4, then BPM, beat or bar alignment. **AUTO** announces DriftMix on the link with a free number from 7 to 15, because players only tell devices they know which of them is the master. Player 1–4 only listens. Enabling **LINK CUE** adds mixer traffic. **LINK SEND** advertises an idle player to the mixer, and with **AUTO** to the players too. None of them sends master beats. Leave the MIDI service enabled. **AUDIO IN** and **ABLETON LINK** are also available.
- **MIDI OUTPUT** gives independent clock, transport, note/CC, song position and clock-while-stopped switches. **MIDI PORTS** configures DIN and USB routing and offsets. **CHANNELS** assigns a transmit channel per deck. Check return routing before enabling through or merge modes.
- **MIDI SEQ** edits the selected deck's triggers. Hold **SHIFT** and press **PLAY** or **STOP** for sequencer transport. The panel transport lights continue to follow the selected deck. For example, put steps on deck 1, load Ducker into deck 2's chain, and choose deck 1 as its source. A step can key the effect without restarting the song. Leave **STEP OUT** off for internal triggers. To drive external gear, enable **NOTE / CC** and **STEP OUT**, then set note, velocity and length. Deck cue presses and incoming notes do not become step output.
- **DRIFTNET** opens network audio settings. Stereo sends decks 1–4 on channels 1–8. Mono uses channels 1–4. Unused track channels are silent. The stereo layout with buses preserves master 33–34, combined effects return 35–36, phones 37–38 and inputs 39–40. The network master is the internal sum even when each physical output carries one deck.

## Development

The instrument binary is `driftmix`, application ID `io.github.hdslave.driftmix`. The launcher directory is `apps/driftmix`. Its configuration file is `driftmix.conf`, environment prefix `DRIFTMIX_` and settings directory `data/driftmix`. Shared songs and plug-ins remain in the launcher's library folders.

Use the project's [build instructions](README-DriftOS.md#build) for the toolchain. The unit build uses `scripts/unit-build.sh`. After it,
`python3 -B tools/driftmix-app.py` checks the ARM application and writes four files to `deliverables/package/`:

- `driftmix-<version>-with-bootloader.zip`: `package.txt`, `app/`, `plugins/` and `autoexec.bin`, for a new stick or an older menu
- `driftmix-<version>-without-bootloader.zip`: `package.txt`, `app/` and `plugins/`, for the `updates` folder of a stick with the [new bootloader](docs/release-zip.md)
- `driftmix-<version>-docs.zip`: the manual, `INSTALL.txt` and the licenses, for reading on a computer
- `driftmix-<version>.sha256`: the checksums

Both ZIPs include the same program and [three instruments](tools/driftmix-plugins.tsv). The launcher updates known older copies and keeps custom builds. The docs ZIP includes their guides and checksums. [Releasing](CONTRIBUTING.md#releasing) describes how a tag becomes a draft release.

The `driftmix-check` preset includes `tests_driftmix` for the player and `tests_snapshot` for deck headers, themes, touch targets and knob labels. Run the focused filters in the [DriftMix workflow](.github/workflows/ci.yml). `tests_snapshot '[driftmix-pictures]'` draws the pictures of this page and the manual, and `tools/driftmix-pictures.py` puts them in place. `tools/setup-pictures.py` draws those of the setup guide.

[The DriftOS README](README-DriftOS.md), [Quest](docs/quest/README.md) and the [stick packager](tools/README.md) are inherited from the sixteen-track sampler and describe DriftOS. The remaining upstream tests cover it too.

## Contributors

- [hdslave](https://github.com/hdslave) is the maintainer. hdslave built DriftOS, porting and combining the features
  from freesp16, LiveSP16 and EMBER16 into one app, and created [DriftNet](https://github.com/hdslave/DriftNet) and
  its [network audio protocol](https://github.com/hdslave/DriftNet-protocol), the bundled hdslave CLAP plug-ins, the DRIFTOS
  theme and the original app artwork. hdslave also started freesp16's
  [`feat/plugin-tracks`](https://github.com/freesp16/freesp16/tree/feat/plugin-tracks) branch, which the
  [sp16plugins](https://github.com/PimpMySP16/sp16plugins) plug-in standard was based on. It brought CLAP instrument
  tracks, CLAP effects in FX slots, plug-in presets, the shared plug-in folder and the first `org.sixteen.screen`
  plug-in screen extension to freesp16, which merged it into main on November 30, 2026. hdslave's other freesp16
  work on main includes the delays' TAPE mode, live-take protection during track swaps, checked storage before
  standby, lit pads with MUTE LED BRIGHTNESS and the Ducker source fix.
- [technopop47](https://github.com/technopop47) wrote the [freesp16](https://github.com/freesp16/freesp16) v2 rewrite that this project builds on and the MIDI clock follower.
- [labestiaroot](https://github.com/labestiaroot) developed the LiveSP16 audio and display fixes, LV2 hosting, and plug-in DSP budget checks adapted for DriftOS. See [LiveSP16 core tracking](UPSTREAM.md) for the individual changes.
- [Tristantinus](https://github.com/Tristantinus) designed EMBER16, whose features were ported to DriftOS: its ten effects, including CHANNEL EQ, TRANSIENT, TAPE ECHO and PLATE REVERB; POLYMETER, FOLLOW ACTIONS, STEP PROBABILITY, lock end modes and MUTE / SOLO MEMORY; MIDI FX and MIDI IN on MIDI tracks; GRAIN, WAVE and TWO BAND time stretch; recorded motion; the aftertouch feel; and its waveform, icon and Trash ideas.

## License

The application is [AGPL-3.0-only](LICENSE) and the [plug-in SDK](sdk/sp16-clap) is MIT. 2000 MODE's amp envelope
is a GPL-3.0-only port of VMPC2000XL's, combined with the application under section 13 of both licenses. See [LICENSING.md](LICENSING.md) and [THIRD_PARTY.md](THIRD_PARTY.md) for source and dependency licenses.

TORAIZ and SP-16 are Pioneer DJ / AlphaTheta trademarks and identify the compatible hardware. This project is
independently maintained.
