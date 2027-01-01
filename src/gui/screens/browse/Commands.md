# BROWSE commands (UiCommand ids; the domain's library adapter keeps the "browse" view current)

- `browse.resume` — a = track 0–15, sent on every entry (TRACK MENU › BROWSE, SHIFT + selector push on HOME, the `ext.browse` key): SEARCH refreshes its results and keeps the focused file. Otherwise it behaves like `browse.open`.
- `browse.open` — a = track 0–15: when the track's sample is a file that exists inside a location (its "$Lib/…" / "$Ext:<name>/…" path, or a "$Bundle/…" or absolute path that lies in one), (re)builds the tree from the locations (LIB-001/002), collapsed, then opens it down to that file and asks the screen to focus it (`BrowseView::focusRow` + `focusSerial`; LIB-018). An empty track, or a file that was moved, deleted or is outside every location, gets the tree as it was last left (its open folders and focused row, kept for the app's run, not across a power-off), or the collapsed roots on the first entry. Sent by ASSIGNED SAMPLE.
- `browse.focus` — a = row: the focused row changed (the view's free space follows its location, LIB-004, and choosing another file resets the seek position).
- `browse.preview` starts the file on row a. Passing −1 stops it and discards its position. Moving to another file or leaving stops the preview.
- `browse.transport` plays or resumes the selected file on row a when b = 1 and pauses it when b = 0. The PREVIEW button uses this command. A positive c starts at (c − 1) thousandths of the song. A zero c preserves normal resume. Only an explicit LINK SEND session targets the remote headphone cue.
- `browse.linkSection` takes the highlighted row in `a` and a position in thousandths (0–999) in `b`. With LINK SEND on it requests a new section of the same file without loading a deck.
- `browse.toggle` expands or collapses row a in the current sort order. An empty folder has one “Empty” row.
- `browse.rename` opens RENAME FILE for row a through the same service as FILES. After a rename the selection follows the file in the open folder.
- SORT uses 0 for A–Z, 1 for Z–A, 2 for smallest first, 3 for largest first, 4 for time order, 5 and 6 for BPM up and down, 7 and 8 for key up and down, and 9 and 10 for PLAYS with fewest or most first. It reorders open folders and search results in place.
- `browse.load` — a = track, b = row, c = LOAD TO (0 TRACK, 1 SLICES, 2 FOLDER → TRACKS): loads the row's file onto the track (undoable). In TEXT results, FOLDER → TRACKS loads matches from the selected folder only. Progress shows in `BrowseView::loading` / `loadingRow`; a failure is the domain's "Can't load" message (error glyph, OK).
- `browse.unload` — a = track: removes the track's sample (undoable). The screen toasts "Unloaded" (UID-683).
- `browse.trash` — a = row: SAMPLE ACTIONS → MOVE TO TRASH uses the same confirmation and project-reference checks as Utility → System → Files.
- `browse.seek` moves the active preview on row a to b thousandths of the song. Knob 6 stages the position locally when silent or paused.
- `browse.analyze` runs offline analysis on the selected row a, stopping and blocking previews until completion or cancellation.
- `browse.cancelAnalysis` cancels the background pass on the original song regardless of the current selection or folder. Progress appears on the ANALYZE button.
- `browse.matchDeck` follows the original key of the selected deck's loaded song across folder and deck changes. While the key is pending it shows all songs. An empty deck, live input or unavailable key ends matching.
- `browse.harmonic` stops following the deck and sets the reference to a (1–24) or clears it with 0. Browser commands refer to visible rows.
- `browse.setting` takes a setting in a (0 SEARCH, 1 SORT, 3 PREVIEW VOLUME, 4 LOAD TO) and its value in b. The control order in deck BROWSE is LOAD DECK, SEARCH, SORT, HARMONIC FILTER, PREVIEW VOLUME, PREVIEW SEEK. The transport and seek positions are transient.

- `browse.pick` — a = 1 when the screen `plugin.browse` opens (before its `browse.resume`), 0 when it closes: the tree chooses a file for the selected track's plug-in (`track/SamplePick.h`). Its file is the assigned one, types it cannot read are disabled and `BrowseView::onlyTypes` says which load.
- `browse.loadPick` — a = row: hands the row's file to that plug-in. The screen stays. A refusal is the "Can't load" message with the plug-in's reason. The track, its sample and the undo history are untouched.

- `browse.search.<text>` searches filenames across indexed locations. Empty text returns to the previous folder tree.

The SEARCH button and knob 2 open the `browse.filterType` keyboard directly. CANCEL preserves the current results. FOLDERS, BACK or turning knob 2 left restores the folder view.

View read: `browse` (BrowseView.h).
