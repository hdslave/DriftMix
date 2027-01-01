// BROWSE draws six touch rows down to the knob captions. Only visible rows request artwork.
#pragma once

#include "base/SongTags.h"
#include "gui/core/Widget.h"
#include "gui/widgets/SongCard.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

namespace gui
{
struct TreeRowModel
{
    enum class Kind : std::uint8_t
    {
        ClosedFolder,
        OpenFolder,
        File,
        Message
    };
    int level = 0;
    Kind kind = Kind::File;
    std::string_view name{}, badge{}, value{}; // value: TEXT results' folder path (x 744)
    bool usb = false, assigned = false, disabled = false;
    float seconds = 0;
    const base::SongTags* music = nullptr;
    std::uint32_t plays = 0;
    bool played = false;
    std::string_view alias {}; // stable across a sort, unique even for duplicate names
};

struct SongScan
{
    std::string_view alias {}; // selected when the scan started, independent of focus and row order
    bool held = false;
};

struct ListTableModel
{
    std::string_view title = "FOLDER", freeSpace{}, sort{};
    std::span<const TreeRowModel> rows;
    float rowOffset = 0;
    int first = 0, focused = -1; // first visible row, focused row (absolute indices)
    bool previewing = false;     // ▶ PREVIEW after the focused file
    float loading = -1;          // progress 0–1 of the focused row's load, < 0 none
    int loadingRow = -1;
    bool sortable = false, musicColumns = false, linkSend = false;
    SongRow song {};
    SongScan scan {};
    std::string_view monitor {};
    std::function<std::string_view(int)> folderCount {}; // visible folder rows only
};

class ListTable
{
public:
    static constexpr RectF kPanel{224, 152, 1040, 520};
    static constexpr RectF kSort{1032, 152, 232, 64};
    static constexpr RectF kMusicSort{1120, 152, 144, 64};
    static constexpr float kDivider = 748.8f;
    static constexpr float kRowY0 = kSort.y + kSort.h, kRowH = 76;
    static constexpr int kVisible = 6;
    static void draw(DrawList&, const UiContext&, const ListTableModel&);
    static void drawRow(DrawList&, const UiContext&, float y, int zebra, const TreeRowModel&, bool focused,
                        bool previewing, const SongCard* song = nullptr, SongScan scan = {});
    // The first visible row that keeps one row of context around `focused` (UID-170).
    static int scrollFor(int focused, int first, int count) noexcept;
};
} // namespace gui
