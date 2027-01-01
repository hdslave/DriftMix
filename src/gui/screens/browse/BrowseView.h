// What BROWSE shows of the sample library (LIB-001…018, UI-310…315; v1 ui/screens/browse/BrowseSource.h, which the
// screen drove itself): view "browse" — the library tree of the selected track as the domain's library adapter keeps
// it (locations, opened folders, TEXT results), flattened in display order. The screen keeps the focus and scroll
// and asks for changes with UiCommands (browse/Commands.md). Null: "Library not available".
#pragma once

#include "base/CueSelection.h"
#include "gui/widgets/ListTable.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>

namespace gui::screens
{
struct BrowseRowInfo // per row, beside the drawn TreeRowModel
{
    bool loadable = false;  // a file that can be loaded (not a folder, not "Empty" / a message)
    float seconds = 0;      // duration for the seek readout, 0 = none
    bool otherType = false; // choosing for a plug-in: a file of a type it does not read
};

struct BrowseView
{
    std::span<const TreeRowModel> rows {};  // the tree, flattened (an empty folder holds one "Empty" row)
    std::span<const BrowseRowInfo> info {}; // same length as rows
    std::string_view title {};              // the list title: empty = FOLDER; TEXT results: `TEXT: "kick"`
    std::string_view query {};
    std::string_view onlyTypes {};          // choosing for a plug-in: what a file of another type answers
    std::string_view freeSpace {};          // "1.0 GB FREE" of the focused row's location (LIB-004)
    std::function<std::string_view(int)> folderCount {};
    SongRow song {};
    bool paused = false, offline = false;
    int analysisPercent = -1;
    std::string_view analysisName {}, analysisAlias {};
    bool analysing = false, analysisHeld = false;
    std::uint8_t harmonicKey = 0; // Camelot reference, zero shows every song
    std::function<std::optional<base::SongTags>()> deckMusic; // queried on opening the harmonic picker
    bool matchDeck = false; // follow the selected deck, including while its key is pending
    bool canTrash = false;
    bool canRename = false;
    bool assignedEmpty = true;              // the selected track has no sample (ASSIGNED SAMPLE, UNLOAD disabled)
    std::uint64_t mediaRevision = 0;
    unsigned deckTargets = 0; // song players, excluding any live input
    bool deck = false, sample = false;
    bool locked = false;
    bool line = false;
    bool linkSend = false;
    base::LinkState linkState = base::LinkState::Off;
    bool previewing = false;                // the focused file plays (▶ PREVIEW)
    float loading = -1;                     // the load's progress 0–1, < 0 none
    int loadingRow = -1;
    int focusRow = -1;          // a row the domain asks the screen to focus (entry, ASSIGNED SAMPLE: LIB-018)
    std::uint32_t focusSerial = 0; // bumps with every focusRow request
};
} // namespace gui::screens
