# Start here

## Welcome {welcome}

DriftMix turns the TORAIZ SP-16 into a four-deck DJ player and mixer. It plays songs from a USB stick and runs beside the unit's own software, which stays untouched.

| On the screen | What it is for |
| **HOME** | Four decks with their faders, EQ, headphone cue, filter and effects |
| **Player** | One deck, large: waveform, cues, loops, slip and key |
| **4 WAVES** and **2 WAVES** | Waveforms under one centre line, to see decks drift |
| **BROWSE** | Songs with artwork, length, BPM and key |
| **DJ SETTINGS** | Sync, audio, MIDI, pads, display and system |

![HOME in the SP-16 CLASSIC theme. Deck 1 is selected, decks 1 to 3 play and deck 4 is paused.](images/home.png)

> Before playing live with version 0.1.1, try your songs, controller and audio outputs on your own SP-16.

## Choose your download {download}

DriftMix runs from a USB stick, and nothing is installed on the SP-16 itself. There are two versions of the ZIP. DriftMix is the same in both. The **bootloader** is the file `autoexec.bin`, the menu in which you choose a program.

![Look at what is on your stick, then take the download on the right.](images/setup-choose.png)

| Choice | For |
| **With bootloader** | A new stick, or one with DriftOS 0.0.7 or earlier, DriftMix 0.1.0-alpha, EMBER16 or another start menu. The file ends in `-with-bootloader.zip` |
| **Without bootloader** | A stick that already has DriftMix 0.1.1 or DriftOS 0.0.8, or later. The file ends in `-without-bootloader.zip` |

> Not sure? Choose the version with bootloader. Both are at [github.com/hdslave/DriftMix](https://github.com/hdslave/DriftMix/releases).

## Prepare a new stick {format}

A new stick has to be FAT32, with one partition. Do not format a stick that is in use: formatting erases everything on it.

### Windows

1. In File Explorer open **This PC**, right-click the stick and choose **Format**.
2. Set **File system** to **FAT32**, not exFAT or NTFS. Leave **Quick Format** on and press **Start**.

### Mac

1. Open **Disk Utility** and choose **View > Show All Devices**. Select the stick's top line in the sidebar.
2. Click **Erase**. Set **Scheme** to **Master Boot Record**, not GUID Partition Map, and **Format** to **MS-DOS (FAT)**. Click **Erase** again.

### Linux

1. Open **Disks** and select the stick.
2. Choose **Format Partition** with the type **For use with Windows (FAT)**.

> Check twice that you chose the right drive. A stick of 32 GB or less is easiest, because some versions of Windows do not offer FAT32 for bigger ones.

### One partition

A Mac adds a small, hidden partition with **GUID Partition Map**, and **Format** in Windows leaves it there. The SP-16 can then open the wrong one, and the menu comes up only at some starts. The [project page](https://github.com/hdslave/DriftMix#check-that-the-stick-has-one-partition) shows how to look for it on each computer, and how to format such a stick.

## Install with bootloader {stick}

For a new stick, and for one with an older start menu.

1. Is the stick in use? Copy all of it to your computer first. Keep the old `autoexec.bin`: with it you can go back.
2. Unpack `driftmix-0.1.1-with-bootloader.zip` on the computer.
3. **Empty stick** — drag `autoexec.bin`, `package.txt`, `app` and `plugins` to the top. Older ZIPs have only the first three.
4. **Stick in use** — copy only `autoexec.bin` to the top. Put the unopened ZIP in the folder `updates`. Make that folder if needed.
5. Make a folder named `Tracks` for your songs if needed. Eject the stick.

![The four items go to the top of an empty stick.](images/setup-with.png)

> Never replace the Plugins folder. You could lose your own plug-ins.

## Install without bootloader {update}

For a stick with the new bootloader. Every later update works like this too, and so does adding another program.

1. Copy the whole stick to your computer as a backup.
2. Put `driftmix-0.1.1-without-bootloader.zip` in the folder `updates` on the stick. **Do not unpack it.** If Safari unpacked it, use the folder it made.
3. Eject the stick and start the SP-16 with it.

![The unopened ZIP goes in the folder updates.](images/setup-without.png)

The bootloader checks the ZIP, installs it in `apps/driftmix` and deletes it from `updates`. Songs, sets, settings and other programs stay as they are. If something is wrong with the ZIP, it stays there and the menu says why.

> Check the version under **DJ SETTINGS > INFO** after each update.

## What changed on the stick {changes}

DriftOS and EMBER16 used to come with a start menu each. The new bootloader is built on EMBER16's, with DriftOS's additions, and starts DriftMix, DriftOS and EMBER16 from one stick.

![Programs are in apps, their settings in data. An update is a ZIP that you put in updates.](images/setup-changes.png)

| On your stick now | With the new bootloader |
| **DriftOS 0.0.7** | Stays where it is with its settings and projects, and appears in the menu |
| **EMBER16** | Stays in `apps/sp16app` with its settings. It may still start by itself: see **Settings** in the menu |
| **Your old menu** | Copy the old `autoexec.bin` from your backup to go back to it |

## Start and stop {start}

Turn your speakers down before the first start. Keep the stick in for as long as DriftMix runs, because songs are read from it while they play.

1. Switch the SP-16 on without the stick. Wait for its usual home screen, then insert the stick. The bootloader installs what is new.
2. In the menu, turn **SELECT** to **DriftMix** and press it, or touch its row.
3. Load a song and set the levels in headphones first.

![The menu lists every program on the stick. The last row is Settings.](images/setup-menu.png)

DriftMix alone on the stick starts by itself after 8 seconds. With more programs, the one you used last does. Touch any control to stop the countdown. Next time you can leave the stick in when you switch the SP-16 on.

| To do this | Do this |
| **Return to the menu** | Hold **SHIFT + BACK** for 2 seconds |
| **Use the SP-16's own software** | In the menu, press **BACK** twice |
| **Take the stick out safely** | Stop the decks, then hold **USB STOP** for 2 seconds |
| **Switch off** | Save the set, use the rear **POWER** switch and wait until the unit is off |

With **RESUME** on, the next start opens the last set as you left it. **AUTOSAVE** keeps a recovery copy. Both are in **DJ SETTINGS > SYSTEM**.

## If it does not start {nostart}

| What you see | What to do |
| **The SP-16's own software stays** | `autoexec.bin` has to be at the top of the stick with exactly that name, and the stick has to be FAT32. Windows can show the name as `autoexec`. Take the stick out, wait for the home screen and insert it again |
| **The menu comes up only at some starts** | The stick may have a second, hidden partition: see [[format]] |
| **Your old menu comes up** | The old `autoexec.bin` is still there. Copy the one from the version with bootloader over it |
| **The menu has no DriftMix row** | The bottom line says why. Copy the files again, or put the ZIP in `updates` |
| **The ZIP stays in updates** | The menu says why: a damaged download, or no room. If it says nothing, the stick has an older menu. Use the version with bootloader |
| **DriftMix returns to the menu** | The bottom line says why |
| **The menu asks for a repair** | Copy your files off the stick, then check or format it on the computer |

### Report a problem

Open an issue at [github.com/hdslave/DriftMix](https://github.com/hdslave/DriftMix/issues) with the version, what you did, and the file `data/bootmenu/log.txt` from the stick. If there is no such file, the SP-16 never read `autoexec.bin`: try another stick.

## Your first mix {firstmix}

Two songs, one crossfade. Use headphones and keep the master low until you know the levels.

1. On **HOME**, tap **LOAD** on deck 1. Highlight a song, then tap it again to load it. Load another on deck 3.
2. Press the panel's **PLAY** key. The selected deck starts.
3. Tap deck 3's title to select it. Turn its volume down and tap **HP CUE** on its strip.
4. Tap **SYNC** on both decks. Their BPM readouts now agree and the beats line up.
5. Start deck 3 on beat one of a bar. You hear it in the headphones only. Compare the four lights above both waveforms.
6. Raise deck 3's fader. Tap **HP CUE** again to take it out of the headphones.
7. Tap **XFADER** at the bottom of HOME and move the fader from **A** towards **B**. Decks 1 and 2 are on side A, decks 3 and 4 on side B.
8. Turn deck 1 down and press **STOP** while it is selected. It returns to its cue point.

> If the beats line up but the bars do not, set beat one by hand. See [[grid]].

# Decks

## The player {player}

Tap a waveform on HOME, or a loaded number at the top, to open the large player. The four numbered keys change decks without stopping the music.

![The player with deck 1 playing. The large wave moves under the centre line and the small one shows the whole song.](images/player.png)

| Control | What it does |
| **Large wave** | Drag or hold for 0.16 seconds to scratch or nudge, as shown by **JOG**. A quick tap leaves playback alone |
| **Small wave** | Tap to jump to the first point you touched. Slide to choose another point before lifting |
| **−4 BEATS** and **+4 BEATS** | Jump one bar. With **SHIFT** held, 16 beats |
| **RESTART** | Play again from the start |
| **SYNC** | Follow the tempo source and its beat |
| **QUANTIZE** | Snap loops and cues to the grid. Allow **BAR** starts in [[seq]] |
| **STRIP** | Give this deck the touch strip, for searching or for scratching |

The panel's **PLAY** and **STOP** keys work on the selected deck. PLAY never pauses. STOP leaves a loop and returns to the cue point.

## Cues and hot cues {cues}

Each deck has one main cue point and sixteen hot cues. They are kept with the song, so they come back when you load it again on any deck.

1. Pause at the place you want and tap **CUE** to set the main cue.
2. Hold **CUE** to listen from there. Let go to return to it.
3. Press play while you hold **CUE** to keep the song running.

While the deck plays, **CUE** stops it and returns to the cue point.

### Hot cues

Tap **HOT CUES** in the player. The loop keys change into sixteen slots. Tap an empty slot to store the position and a filled one to jump there. Hold **SHIFT** and tap a slot to clear it. **LOOPS** brings the loop keys back.

DriftMix offers **1** at the first audible downbeat and **2** when the full beat enters after an intro. Check them in headphones. If the beat starts immediately or the change is unclear, **2** can stay empty.

Your cues take priority. Clearing a default keeps it empty. Saved projects keep their own cues.

In **SLICE** pad mode, the sixteen pads store and recall the sixteen hot cues of the selected deck.

> Cues land on the nearest beat while **QUANTIZE** is on. Turn it off to place one freely.

## Loops {loops}

Every player opens on its loop keys. A lit key and a highlighted part of the wave show the loop that runs.

![Deck 1 in a four-beat loop. The highlighted part repeats until you tap EXIT.](images/loop.png)

| Key | What it does |
| **LOOP IN** and **LOOP OUT** | Set the start and the end by hand. Works without a beat grid |
| **1** to **32 BEATS** | Start a loop of that length on the grid |
| **HALVE** and **DOUBLE** | Change the length and keep the start. HALVE goes below one beat |
| **EXIT** | Play on from here |
| **RELOOP** | Go back to the last loop and start it again |

Seeking out of a loop, cueing or scratching also ends it. The longest loop is about 24 seconds at 44.1 kHz and 11 seconds at 96 kHz. The shortest is 1/64 second.

## Slip {slip}

With **SLIP** on, the song keeps moving silently underneath while you loop, scratch or hold a hot cue. When you let go, playback continues where the song would have been.

1. Tap **SLIP** in the player before you start.
2. Loop, scratch, or hold a hot cue on the screen. A second marker keeps moving through the wave.
3. Tap **EXIT** or let go. The deck returns to the second marker.

Turn **SLIP** off first if you want to stay where you are.

> A return to a place that is no longer in memory needs a read from the stick. Try long slips in headphones first.

## Beat one and the grid {grid}

DriftMix finds the beats of a song and counts bars from the first one. When the count starts on the wrong beat, correct it once.

1. Open the player and watch the four beat lights.
2. Tap **SET 1** above them as you hear the first beat of a bar. You can also pause, place the wave on that beat and tap.
3. To go back to the automatic count, hold **SHIFT** and tap **RESET 1**.

The bar lines, the lights and sync all use the correction. It stays with the song on every deck and after a restart. Tempo, cues and the sound file do not change.

### When there is no grid

The jump keys and beat loops wait for one, and **SYNC** needs it. Cues, manual loops and tempo work without it. Drum-free intros, live drummers and tempo changes can leave a song without a reliable grid.

## Tempo and key {key}

Knob 5 on HOME changes the selected deck's tempo. The player has **TEMPO** on knob 1 and **KEY** on knob 3, and shows both beside the time.

| To do this | Do this |
| **Change tempo, keep the pitch** | Turn **TEMPO** |
| **Change the pitch, keep the tempo** | Turn **KEY**, one semitone a step |
| **Change key from the pads** | In **SCALE** mode, pads 1 to 16 set −4 to +11. With **SHIFT**, +4 to −11 |
| **Send a deck's tempo to the set** | With **INTERNAL** clock, hold **SHIFT** and tap **BPM** in the header |

While **SYNC** is on, the tempo comes from the source and the word **SYNC** stands under the knob.

> Knobs turn in coarse steps. Hold **SHIFT** for finer ones where the knob has no second function.

## Stacked waves {waves}

Tap the stacked waveforms beside the XY crosshair on HOME to see the decks under one centre line. The icon shows how many waves will open. Beats that line up on the screen line up in the room.

![Four waves. The long ticks mark beat one of each bar.](images/waves-four.png)

| Control | What it does |
| **4 WAVES** and **2 WAVES** | Change the layout. HOME remembers the last one |
| **PAIR** | In 2 WAVES, step through the six pairs. With **SHIFT**, backwards |
| **4**, **8** or **16 BEATS** | Show less or more of the song |
| **LOOP 4** | Start a four-beat loop. **EXIT** ends it |
| A deck's name | Select it for the knobs |
| A deck's wave | Open its player |

## The pads {pads}

Pads 1 to 4 belong to decks 1 to 4. In **SLICE** and **SCALE** all sixteen pads play the selected deck. In the other modes pads 5 to 16 stay dark. Choose the mode with the keys beside them.

| Mode | Pads | With SHIFT |
| **PLAY** | Play or pause the deck | Pause the deck |
| **TRACK** | Select the deck, and nothing else | The same |
| **MUTE** | Mute or unmute the deck | Mute the other three. Again to unmute all |
| **SLICE** | Store or recall hot cues 1 to 16 | Clear the cue |
| **SCALE** | Key −4 to +11, one semitone a pad. Pad 5 is the song's own key | Key +4 to −11, pad 5 is the same |

Hold **MUTE** and tap pads for a quick mute. The earlier mode returns when you let go. Hold **TRACK** and tap a pad to select a deck from any mode.

A muted deck turns grey and keeps moving, so it is still in time when you bring it back.

> **SHIFT LATCH** in **DJ SETTINGS > PADS & STRIP** makes SHIFT a switch: press once for on, again for off.

# Mixer

## Levels and EQ {mixer}

Every strip on HOME has a fader, a level meter and three EQ marks. Tap anywhere on a fader to set the level at once, or drag to ride it.

| Knob | Selected deck | With SHIFT |
| **1** | Volume | Pan |
| **2** | EQ low, a shelf at 200 Hz | Send A |
| **3** | EQ mid, centred at 1 kHz | Send B |
| **4** | EQ high, a shelf at 4 kHz | Return A |
| **5** | Tempo | Return B |
| **6** | Master | Headphones |

Each EQ band goes from −15 to +15 dB in steps of 0.5 dB. The knob catches at 0 dB, even in a fast turn. Pause for a moment or keep turning to pass through. With all three bands at 0 dB the EQ leaves the sound alone.

A mark left of the centre line is a cut, right of it a boost. The EQ sits after the inserts and before the sends and the fader. The headphone cue does not hear it.

> Several full songs at once add up. Lower the faders before the master meter reaches red.

## Headphone cue {cue}

Listen to a deck before the room does. **HP CUE** on a strip sends that deck to the headphones, whatever its fader, mute and crossfader do.

![HP / LINK CUE with deck 3 in the headphones.](images/cue.png)

| Control | What it does |
| **Deck 1** to **4** | Add or remove a deck. Several can play together |
| **CUE / MASTER** slider | Blend the cue with the master |
| **SPLIT** | Cue in the left ear, master in the right, both in mono |
| **IN 1**, **IN 2** and **IN 1-2** | Listen to the line input |
| **CLEAR CUE** | Back to the master alone |
| **HEADPHONES** knob | Headphone level |

## Crossfader {xfader}

On HOME, tap **XFADER** between **EXT** and **MASTER** to blend side **A** with side **B**. New sets put decks 1 and 2 on A, decks 3 and 4 on B. Tap a deck to move it to the other side.

![The crossfader page with AUTO, both high-pass filters and the three curves.](images/xfader.png)

| Control | What it does |
| **FULL CENTRE** | Both sides at full level in the middle |
| **EQUAL POWER** | Each side about 3 dB down in the middle |
| **CUT** | Each side opens within the first 4 % of travel |
| **AUTO** | Move to the other side by itself, over 1, 2, 4 or 8 pattern lengths |
| **HPF A** and **HPF B** | A high-pass filter for all decks on one side |
| **STRIP** | Put the crossfader on the touch strip |
| **XFADER ON** | Switch it off to mix with the faders only |

## Effects {fx}

There are three places for effects. Every effect has six knobs, and the built-in ones under **STOCK** also have a graph to drag.

| Place | How to open it | Slots |
| **A deck's inserts** | Tap **FX** on its strip | Three for a deck |
| **Sends A and B** | Tap **FX** on a deck or **MASTER**, then **SEND A** or **SEND B** | Four each |
| **Master** | Tap **MASTER** | Four |

Turn a deck's **Send A** and **Send B** up with **SHIFT** and knobs 2 and 3. Send A can be taken before or after the fader. Send B always follows the fader. Both follow the crossfader.

### Drag an effect

Drag the graph sideways for one control and up or down for the other. Arrows above the readouts show which two move. On **2 BAND EQ** and **MULTI MODE FILTER** you can take hold of the points themselves.

**MASTER METER** beside the master slots shows levels, stereo image, tuning and spectrum.

## Master XY and deck XY {xy}

An XY pad plays an effect with one finger. Each player has a small one for its own deck. **MASTER XY** controls the mix.

1. On HOME, tap the square crosshair beside **MASTER** and pick an effect.
2. Under **TRACKS**, choose what it works on: the full mix, one side of the crossfader or any of the four decks.
3. Slide a finger over the pad. The effect ends when you let go.
4. Tap **HOLD** to keep it on, or **MARBLE** to throw the point and let it roll.

| Badge on HOME | Meaning |
| Green **XY** | The deck's own pad is held |
| Amber **XY** | A held **MASTER XY** works on this deck |
| Green and amber | Both |

> With **MARBLE** and gravity **OFF**, the point slows down over the release time while the effect stays on. **ZERO** lets it keep moving.

## Analog filter {filter}

The SP-16 has one real analog filter in stereo. Any deck can use it, alone or with others.

1. Tap **FILTER** on one or more strips. An outline means the deck is assigned and the filter is still off.
2. Press **ACTIVE** beside the filter knobs on the panel. The button on the screen fills and you hear it.
3. Turn the panel's filter knobs.
4. Tap **FILTER** again to take a deck out. When the last one leaves, the filter switches off.

With no deck assigned, **ACTIVE** filters the whole master.

### With an external mixer

In **EXTERNAL** mode only one deck at a time can use the filter, because each deck has its own outputs. Without a deck it works on OUT 1-2.

> Several decks share one filter as a sum. Leave some headroom.

## Outputs {outputs}

**MIXER MODE** in **DJ SETTINGS > AUDIO** decides what comes out of the back. Lower all levels before you change it.

| Outputs | INTERNAL | EXTERNAL |
| **OUT 1-2** | Stereo master | Deck 1 |
| **OUT 3-4** | Silent | Deck 2 |
| **OUT 5-6** | Silent | Deck 3 |
| **OUT 7-8** | Silent | Deck 4 |
| **PHONES** | Cue and master | Cue and master |

Use **EXTERNAL** with a separate mixer. Each pair carries its deck after the inserts, the crossfader, pan and fader. Switch **XFADER** off and set the deck faders to full if the other mixer does the mixing.

Send returns and master effects are not in the four separate pairs.

> The master still exists in EXTERNAL mode. You hear it in the headphones and in DriftNet.

## Line input {line}

A turntable preamp, a phone or another player can use IN 1-2. Start with the levels down. Tap **EXT** on HOME to open **IN 1-2**.

![IN 1-2 can replace one deck or become a fifth strip.](images/line.png)

| Choice | What happens |
| **DECK 1** to **DECK 4** | The deck pauses and its strip carries the input, with its inserts, sends and crossfader side |
| **5 THRU** | The input gets a strip of its own beside the four decks, with three effects. It goes straight to the master |
| **OFF** | No input. Press play to carry on with the deck's song |

**CUE IN 1-2** lets you listen first, even with the input off. The input is always off when you open a set.

# Music library

## Load a song {load}

Tap **LOAD** on a deck to open **BROWSE**. Selecting a song is silent. If its title or filename is too long to fit, it scrolls after a short pause.

![BROWSE for deck 1. The tick marks the loaded song. PLAYED marks a song heard this session.](images/browse.png)

| Control | What it does |
| Tap a song | Highlight it |
| Tap it again, or push the selector | Load it on the deck shown at the top |
| Knob 1, **LOAD DECK** | Choose another deck |
| **SEARCH** or knob 2 | Turn right to search filenames, left for folders |
| **FILE ACTIONS** | Eject the deck's song and other file work. The file stays |

Tap **SEARCH**, type part of a filename and push the selector. DriftMix searches the saved USB index, including subfolders. Press **BACK** to return.

A playing deck refuses a new song while **LOCK PLAYING DECKS** is on. Pause it first. The setting is in **DJ SETTINGS > DECKS**.

## Preview in headphones {preview}

Listen to a song without loading it. Preview plays in the headphones only and never reaches the master.

1. Highlight a song and tap the play triangle on **PREVIEW**.
2. Turn **PREVIEW SEEK** to move through the song. Each step is 2.5 % of its length, or 0.2 % with **SHIFT**.
3. Tap the pause bars to stop and hold the place.
4. Turn **PREVIEW VOLUME** to match the level.

Another song, or leaving BROWSE, ends the preview.

### If nothing plays

Playing decks come first when the stick is busy. Preview gives up after about three quarters of a second. Tap it again. While **ANALYZE** runs, preview waits until the scan ends.

> With USB headphones on the same pair as the main output, the main output wins and preview stays silent. Give the headphones a pair of their own.

## Analyse songs {analyse}

Analysis finds the waveform, beat grid, BPM and key. It can also set hot cues **1** and **2**. Load a song to start, or prepare it before a set in BROWSE.

1. In BROWSE, highlight a song and tap **ANALYZE**. The key fills from left to right.
2. Keep working. You can scroll, sort, mix or load meanwhile. The song's row shows **ANALYZING**.
3. Tap **CANCEL** to stop it.

**SCAN PAUSED** means that playing decks need the stick or the processor. The scan goes on by itself.

DriftMix saves the waveform and grid with your cues and beat one. The browser saves BPM, key and folder listings and checks for changes when you return. Removing a song’s data in **DJ SETTINGS > DECKS > SONG DATA** also clears its play count.

| In the list | Meaning |
| **124** | BPM or key from the file's own tags |
| **~124** | An estimate from listening |
| **-** | No reliable answer |

> Let a scan finish, or cancel it, before you hold **USB STOP**.

## Sort and match keys {sort}

Tap **SORT** or turn knob 3 to order by name, **PLAYS**, **BPM** or **KEY**. Folders stay first. Choose **FEWEST FIRST** to find songs you rarely play.

**PLAYED** marks songs played since you started DriftMix. The number counts plays across sessions, once per deck load. Preview, holding CUE and resuming a paused song do not add plays.

Keys use the Camelot wheel: a number from 1 to 12 with **A** for minor and **B** for major. A minor is **8A** and C major is **8B**.

### Find songs that fit

Tap **HARMONIC FILTER** above knob 4 and choose **SELECTED DECK**. The filter follows the song loaded on the deck you select with knob 1. Browsing other songs keeps that reference. Turn knob 4 to pick a key manually or choose **SHOW ALL SONGS** to clear the filter.

| From 8A, try | Why |
| **8A** | The same key |
| **8B** | The major key with the same notes |
| **7A** or **9A** | One step on the wheel |

> The list shows the key of the file. If you changed a deck's key, count that in and check with your ears.

## Files that work {files}

DriftMix plays WAV, AIFF, FLAC and MP3. It also reads unprotected mono and stereo M4A (AAC or ALAC), raw AAC (ADTS), WMA and Ogg (Vorbis or Opus). Use 44.1 kHz files for the least work.

| Folder on the stick | Shown in BROWSE as |
| `Tracks` at the top of the stick, for your songs | **TRACKS** |
| `PIONEER DJ SAMPLER/Samples` | **USB SAMPLES** |
| `PIONEER DJ SAMPLER/RenderedAudio` | **USB RENDERS** |
| `Samples` at the top of the stick | **OLDER USB SAMPLES** |

BPM and key tags in the file are used first. Notes, Camelot and Open Key are all understood.

### What stays in memory

Each deck keeps a window of the song in memory and reads ahead from the stick. Cue points keep their first moment ready. A long jump to a new place can need a short read, so listen for it in headphones before you rely on it.

MP3 and raw AAC can need an indexing pass on load.

> A damaged file leaves the deck's old song in place. Damage later in a song can stop that deck.

# Sync and connections

## Tempo source {sync}

One tempo leads and every deck with **SYNC** on follows it. Tap the circular arrows beside the settings gear to choose the source in **SYNC I/O**.

![SYNC I/O with the internal clock as the source.](images/sync.png)

| Source | What decks follow |
| **INTERNAL** | The BPM in the header |
| **MIDI CLOCK** | Clock on the port from **SYNC SETUP** |
| **PRO DJ LINK** | A player on the network, by BPM, beat or bar |
| **AUDIO IN** | The beat heard on the line input |
| **ABLETON LINK** | A Link session on the network |

A deck needs a beat grid to follow the beat. If the source goes away, **CLOCK** in the header warns you. **HOLD BPM** then keeps the last tempo. Tap it to change to **STOP ON LOSS**.

## PRO DJ LINK tempo {link}

Follow a CDJ or another linked player over Ethernet. DriftMix listens to its tempo and beat. It never becomes the tempo master.

1. Connect the SP-16 and the player to the same wired network.
2. In **SYNC I/O**, tap **PRO DJ LINK**.
3. Choose **AUTO** or player 1 to 4 as the master.
4. Choose what to follow: BPM, beat or bar.
5. Turn **SYNC** on for each deck and compare in headphones.

You need no router: on a plain switch or a direct cable, the SP-16 gives itself an address in about ten seconds. With **AUTO**, DriftMix also announces itself to the players, so that they tell it which of them is the master.

Leave the MIDI service on while you use the link.

> This feature still has to be proven with real players on the SP-16. Test it with your own equipment before you depend on it.

## Hear a linked player {linkcue}

**LINK CUE** plays the preview of a linked player, such as a CDJ-3000, in the SP-16's headphones. Tempo sync is separate and does not have to be on.

1. Connect both to the same wired network, with one mixer on the link.
2. Turn the headphones low. Open **HP / LINK CUE** and tap **LINK CUE**.
3. Wait a few seconds for **LINK READY** and move the blend towards **CUE**.
4. Touch a waveform on the player. **PLAYER n / PREVIEW** shows what you hear.
5. Tap **LINK CUE** again to stop.

| Message | Meaning |
| **WAITING FOR LINK PLAYER** | No player with this feature found yet |
| **ANOTHER MIXER ON LINK** | DriftMix waits until the other mixer leaves |
| **LINK CUE UNAVAILABLE** | Check the network and the headphones, then switch it off and on |

> Experimental until tested on the SP-16 with real players.

## Send a preview to a mixer {linksend}

**LINK SEND** does the opposite. A song that you preview in BROWSE plays in the headphones of a linked mixer, such as a DJM-900NXS2.

1. On the mixer, turn its headphones low and switch its **LINK CUE** on.
2. In **HP / LINK CUE**, tap **LINK SEND** and wait for **SEND READY**.
3. Open **BROWSE**, highlight a song and tap **PREVIEW**.
4. Tap the strip **TAP TO SEEK** to hear another part, up to 30 seconds at a time.
5. Tap **LINK SEND** again when you are done.

While it is on, tapping a song a second time previews it. Hold **SHIFT** and tap to load it on a deck.

| Message | Meaning |
| **WAITING FOR LINK MIXER** | No mixer found |
| **WAITING FOR MIXER CLOCK** | Found, but not ready for previews |
| **NO FREE LINK PLAYER** | All player numbers are taken |
| **ENABLE LINK CUE ON MIXER** | The mixer has the preview switched off |

> Use a separate network that you trust. The audio is not encrypted.

## MIDI {midi}

DriftMix can follow MIDI clock and send its own. Each part has its own switch in **SYNC I/O**.

| Switch | What it sends |
| **CLOCK** | MIDI clock |
| **TRANSPORT** | Start, stop and continue |
| **NOTE / CC** | Notes and controllers from the sequencer |
| **POSITION** | Song position |
| **CLK AT STOP** | Clock while stopped |

**MIDI PORTS** sets up DIN and USB. **CHANNELS** gives each deck a channel. **MIDI SETUP** has the inputs.

> Look at the cables before you switch a port to thru or merge. A loop sends every message round and round.

## The MIDI sequencer {seq}

**SEQ** on HOME opens **MIDI SEQ** with sixteen steps for the selected deck. They can key an effect or play external equipment. They never restart the song.

1. Select a deck and tap **SEQ**.
2. Set steps with the sixteen step keys.
3. For external equipment, switch on **NOTE / CC** in SYNC I/O and **STEP OUT** in the sequencer. Set note, velocity and length.

Start the drums first and synced songs follow their count. Start a synced song first and the drums join at its bar and beat. Stop or pause the leader and the next playing deck keeps the tempo, bar and beat. After **SHIFT + STOP**, **SHIFT + PLAY** rejoins a running synced song without moving it.

### Start another synced song

With **INTERNAL**, choose **DJ SETTINGS > DECKS > MIDI SEQUENCER > SYNC START**. DriftMix remembers your choice.

**BAR** (default) with **QUANTIZE** on moves the incoming song to the nearest matching bar and beat. If the drums are halfway through beat two of bar three, the song joins there. The saved cue stays put.

**BEAT** starts immediately on the closest beat. Turning **QUANTIZE** off does the same.

### Count four or eight bars

DriftMix starts in **4 BARS**. The four blue markers under **BPM / CLOCK** and the blue BAR keys count bars 1–4, then repeat.

Choose **8 BARS** in **DJ SETTINGS > DECKS > MIDI SEQUENCER > BAR MODE**. DriftMix remembers your choice. Switching back to four keeps the steps in bars 5–8.

### Pump one deck from another

Put steps on deck 1. Load **Ducker** in deck 2's chain and choose deck 1 as its source. Leave **STEP OUT** off.

## DriftNet {driftnet}

DriftNet carries the decks to a Mac over an Ethernet cable, each on its own channels. Open **DRIFTNET** in SYNC I/O.

| Channels | STEREO TRACKS on | STEREO TRACKS off |
| **1 to 8** | Decks 1 to 4 in stereo | Decks 1 to 4 in mono on 1 to 4 |
| **33 and 34** | Master | The same |
| **35 and 36** | Effect returns | The same |
| **37 and 38** | Headphones | The same |
| **39 and 40** | Line input | The same |

Channels 33 to 40 are there with **STEREO BUSES** on. All other channels are silent.

1. Install the DriftNet driver on the Mac.
2. Connect the Mac and the SP-16 with an Ethernet cable.
3. Leave **CONNECTION** on **AUTO** and pick DriftNet as the input in your recording program.

The network master is always the full mix, also in **EXTERNAL** mode.

# Sets and settings

## Save a set {project}

A set keeps the songs on the decks, levels, EQ, effects and routing. Tap the page symbol at the top left of HOME.

| Choice | What it does |
| **SAVE** | Update this set |
| **SAVE AS** | Keep another version under a new name |
| **SAVE AS PACKAGE** | Collect the set and its audio in one place, to move it to another stick |
| **CREATE NEW** | Start with empty decks |

New files go to the stick. **SAVE TO** in **DJ SETTINGS > SYSTEM** can change that to the internal storage.

### Sets from DriftOS

DriftMix opens DriftOS projects and uses the first four tracks as its channels. Save them under a new name, so that the sixteen-track original stays as it is.

> Songs are not copied into a set. If you move or rename a file, the deck cannot find it. A package avoids that.

## Settings {settings}

Tap the gear. The top row has shortcuts, the eight tiles below hold everything else. **BACK** returns to the tile you came from.

![DJ SETTINGS with its shortcuts and eight pages.](images/settings.png)

Tap a value or push the selector to change it. Turn, then push again to keep it. **BACK** leaves it as it was. To try Cloud Pop, choose **DISPLAY → THEME → CLOUD POP**.

| Page | Look here for |
| **DECKS** | Load lock, preview level, song data, sync start, bar mode, metronome |
| **PADS & STRIP** | Pad feel and lights, touch strip, shift latch |
| **DISPLAY** | Theme, brightness, screen saver, scrolling names, web display |
| **SYSTEM** | Resume, autosave, where files go, date and time, files |

## The touch strip {strip}

The strip beside the pads can search, nudge, bend pitch, repeat, scratch or move the crossfader. The key beside it changes what it does.

| Setting | What it does |
| **FOLLOW SELECTED DECK** | On: the strip always works on the selected deck. Off: search and jog stay with the deck they were given |
| **PITCH RANGE** | How far a bend goes |
| **REPEAT ZONES** | The note lengths along the strip |
| **USER1** and **USER2** | Your own assignments |

They are in **DJ SETTINGS > PADS & STRIP**. Lift your finger after you change decks. The strip then takes the new one.

**STRIP** on the crossfader page and **STRIP** on the XY page take the strip over until you switch them off.

## Samples and plug-ins {sources}

A channel does not have to be a deck. It can play a sample or a plug-in instrument in its place.

1. Hold **TRACK** and tap a pad to select the channel. Pause its deck.
2. Tap the plug icon at the bottom left of HOME and choose **SAMPLE** or **PLUGIN**.
3. Tap **LOAD** for a sample or **PICK** for a plug-in.
4. Tap **EDIT SAMPLE** or **EDIT PLUGIN** for its sound. Tap **SEQ** on the bottom panel for its steps.

With **INTERNAL** selected, play a song with its **SYNC** off. Tap **SYNC** beside **FX** on each plug-in strip you want to join. **SYNC ARMED** waits for a beat grid. **SYNC DECK 2** means deck 2 leads. Use **MIDI SEQ** or the plug-in's own pattern mode.

When the leader stops, the longest-running song or plug-in still playing keeps the tempo and bar count. With two patterns playing, **STOP** stops the selected one. **PLAY** brings it back on the current step, last in play order. **SHIFT + STOP** stops both patterns. Opening a set clears the switches.

**DECK** recalls the song. A source change clears the channel's knob movements. Undo restores them.

Anvil, Foundry and Slink share the `Plugins` folder with DriftOS. With Foundry 0.8.0-sp16.5 or later, select a drum and tap a step key to add or remove just that drum.

![The track menu of deck 1, with its device chain, mixer, LFO and XY pad.](images/deck-menu.png)

# Reference

## Keys at a glance {keys}

| Press | What happens |
| **PLAY** | Start the selected deck |
| **STOP** | Return it to its cue point |
| **SHIFT + PLAY** or **SHIFT + STOP** | Start or stop the sequencer |
| Hold **TRACK**, tap a pad | Select that deck |
| Hold **MUTE**, tap a pad | Mute that deck |
| **SHIFT** and a pad in **MUTE** mode | Mute the others |
| **SHIFT** and knobs 1 to 6 on HOME | Pan, sends, returns, headphones |
| **SHIFT** and the wave key | The other wave layout |
| **SHIFT** and **−4** or **+4 BEATS** | Jump 16 beats |
| **SHIFT** and **SET 1** | Automatic beat count |
| **SHIFT** and a hot cue | Clear it |
| **SHIFT** and **BPM** | Take the deck's tempo |
| Hold **SHIFT + BACK**, 2 seconds | Return to the start menu |
| Hold **USB STOP**, 2 seconds | Release the stick |

## Solve a problem {trouble}

| What you notice | What to try |
| **A deck does not load** | It is playing and locked. Pause it first |
| **No sound from a deck** | Look at mute, its fader and its crossfader side. Is **MIXER MODE** right for your cables? |
| **No sound at all in EXTERNAL** | Each deck is on its own pair. Connect all four |
| **SYNC does nothing** | The song has no beat grid yet, or the source is gone. Look at **CLOCK** |
| **Beats fit, bars do not** | Set beat one again with **SET 1** |
| **The headphones are silent** | Turn **HEADPHONES** up. Tap **CLEAR CUE** to hear the master |
| **Preview is silent** | Tap it again, or wait for **ANALYZE** to finish |
| **A strip is grey** | The deck is muted |
| **The filter does nothing** | Press **ACTIVE** on the panel |
| **A jump stutters** | The place was not in memory yet. Use a hot cue there |
| **Songs are missing** | They must be in `Tracks` at the top of the stick. Is a **HARMONIC FILTER** on? |

To report a fault, note the version from **DJ SETTINGS > INFO** and what you did, and keep the file `data/bootmenu/log.txt` from the stick.

## Glossary {glossary}

| Word | Meaning |
| **Beat grid** | The beats of a song as DriftMix found them |
| **Bootloader** | The file `autoexec.bin` on the stick. It shows the menu in which you choose a program |
| **Channel** | One of the four strips. It carries a deck, a sample, a plug-in or the line input |
| **Cue** | A marked place in a song. Also: to listen in headphones |
| **Deck** | A player for one song |
| **DriftNet** | Audio over an Ethernet cable to a Mac |
| **Insert** | An effect that a whole deck runs through |
| **Master** | The complete mix |
| **PRO DJ LINK** | The network that CDJ players and DJM mixers share |
| **Quantize** | Move to the nearest beat |
| **Return** | The level at which a send effect comes back |
| **Send** | A copy of a deck for a shared effect |
| **Set** | What **SAVE** keeps: decks, mixer, effects and routing |
| **Slip** | The song moves on silently while you loop or scratch |

## Index A to M {indexam}

| Ableton Link | [[sync]] |
| Analog filter | [[filter]] |
| Analysis | [[analyse]] |
| Autosave | [[start]] |
| Bar mode | [[seq]] |
| Beat grid | [[grid]] |
| Bootloader | [[download]] [[changes]] |
| Browse | [[load]] |
| Camelot keys | [[sort]] |
| Channels, MIDI | [[midi]] |
| Clock source | [[sync]] |
| Crossfader | [[xfader]] |
| Cue point | [[cues]] |
| Curves | [[xfader]] |
| Deck lock | [[load]] |
| Downloads | [[download]] |
| DriftNet | [[driftnet]] |
| DriftOS | [[changes]] |
| Ducker | [[seq]] |
| Effects | [[fx]] [[xy]] |
| EMBER16 | [[changes]] |
| EQ | [[mixer]] |
| External mixer | [[outputs]] |
| File types | [[files]] |
| First mix | [[firstmix]] |
| Folders | [[files]] |
| Formatting | [[format]] |
| Glossary | [[glossary]] |
| Harmonic filter | [[sort]] |
| Headphones | [[cue]] [[preview]] |
| HOME | [[welcome]] |
| Hot cues | [[cues]] [[pads]] |
| Inserts | [[fx]] |
| Installing | [[stick]] [[update]] |
| Key of a song | [[key]] [[sort]] |
| Knobs | [[mixer]] |
| Line input | [[line]] |
| Link Cue | [[linkcue]] |
| Link Send | [[linksend]] |
| Loops | [[loops]] |
| Marble | [[xy]] |
| Master effects | [[fx]] |
| Meters | [[fx]] |
| MIDI | [[midi]] |
| Mixer mode | [[outputs]] |
| Muting | [[pads]] |

## Index N to Z {indexnz}

| Network audio | [[driftnet]] |
| Outputs | [[outputs]] |
| Package | [[project]] |
| Pads | [[pads]] |
| Player | [[player]] |
| Plug-ins | [[sources]] |
| Power off | [[start]] |
| Preview | [[preview]] |
| PRO DJ LINK | [[link]] [[linkcue]] |
| Problems | [[trouble]] [[nostart]] |
| Quantize | [[player]] |
| Resume | [[start]] |
| Samples | [[sources]] |
| Saving | [[project]] |
| Scratching | [[player]] |
| Sends | [[fx]] |
| Sequencer | [[seq]] |
| Set 1 | [[grid]] |
| Settings | [[settings]] |
| Shift latch | [[pads]] |
| Shortcuts | [[keys]] |
| Slip | [[slip]] |
| Song data | [[analyse]] |
| Sorting | [[sort]] |
| Split cue | [[cue]] |
| Stick | [[format]] [[stick]] |
| Sync | [[sync]] [[seq]] |
| Tempo | [[key]] |
| Themes | [[settings]] |
| Touch strip | [[strip]] |
| Updating | [[update]] |
| USB stop | [[start]] |
| Waves | [[waves]] |
| XY pads | [[xy]] |
