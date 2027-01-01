#include "gui/widgets/ListTable.h"

#include "gui/core/UiState.h"
#include "gui/theme/Draw.h"
#include "gui/theme/Glyphs.h"
#include "gui/widgets/Scrollbar.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>

namespace gui
{
namespace
{
namespace tk = ::gui::tokens;
constexpr float kX = 224, kW = 1040;
// Leave the focus stripe visible. File titles stay aligned while artwork arrives.
constexpr float kCoverX = kX + 4, kLabelX = kCoverX + ListTable::kRowH + 12;

// One physical pixel at the panel scale. Keep a full gap before the first music field.
constexpr float kTitleEnd = ListTable::kDivider - 20;
constexpr float kKeyCentre = 956, kFieldSpacing = 112;
constexpr float kBpmCentre = kKeyCentre - kFieldSpacing, kPlaysCentre = kKeyCentre + kFieldSpacing;

float textW(const UiContext& ctx, TextStyleId s, std::string_view t)
{
    return ctx.measure ? ctx.measure(s, t) : 8.6f * static_cast<float>(t.size());
}

// 1.5 lpx line icons on a 20 lpx grid (browse.py folder_icon / file_icon).
void folderIcon(DrawList& dl, float x, float y, bool open, std::uint32_t c)
{
    if (open)
    {
        glyph::line(dl, x, y + 4, x + 7, y + 4, 1.5f, c);
        glyph::line(dl, x + 7, y + 4, x + 9, y + 6, 1.5f, c);
        glyph::line(dl, x + 9, y + 6, x + 18, y + 6, 1.5f, c);
        glyph::line(dl, x, y + 4, x, y + 17, 1.5f, c);
        glyph::line(dl, x, y + 17, x + 16, y + 17, 1.5f, c);
        glyph::line(dl, x + 16, y + 17, x + 19, y + 8, 1.5f, c);
        glyph::line(dl, x + 19, y + 8, x + 3, y + 8, 1.5f, c);
        glyph::line(dl, x + 3, y + 8, x, y + 17, 1.5f, c);
        return;
    }
    glyph::line(dl, x, y + 4, x + 7, y + 4, 1.5f, c);
    glyph::line(dl, x + 7, y + 4, x + 9, y + 6, 1.5f, c);
    glyph::line(dl, x + 9, y + 6, x + 19, y + 6, 1.5f, c);
    glyph::line(dl, x + 19, y + 6, x + 19, y + 17, 1.5f, c);
    glyph::line(dl, x + 19, y + 17, x, y + 17, 1.5f, c);
    glyph::line(dl, x, y + 17, x, y + 4, 1.5f, c);
}

void fileIcon(DrawList& dl, float x, float y, std::uint32_t c)
{
    glyph::line(dl, x + 2, y, x + 12, y, 1.5f, c);
    glyph::line(dl, x + 12, y, x + 17, y + 5, 1.5f, c);
    glyph::line(dl, x + 17, y + 5, x + 17, y + 20, 1.5f, c);
    glyph::line(dl, x + 17, y + 20, x + 2, y + 20, 1.5f, c);
    glyph::line(dl, x + 2, y + 20, x + 2, y, 1.5f, c);
    glyph::line(dl, x + 5, y + 12, x + 7, y + 8, 1.5f, c);
    glyph::line(dl, x + 7, y + 8, x + 9, y + 14, 1.5f, c);
    glyph::line(dl, x + 9, y + 14, x + 11, y + 9, 1.5f, c);
    glyph::line(dl, x + 11, y + 9, x + 13, y + 12, 1.5f, c);
}
} // namespace

int ListTable::scrollFor(int focused, int first, int count) noexcept
{
    const int maxFirst = std::max(0, count - kVisible);
    if (focused < 0)
        return std::clamp(first, 0, maxFirst);
    if (focused < first + 1)
        first = focused - 1;
    if (focused > first + kVisible - 2)
        first = focused - kVisible + 2;
    return std::clamp(first, 0, maxFirst);
}

void ListTable::drawRow(DrawList& dl, const UiContext& ctx, float ry, int zebra, const TreeRowModel& r, bool focused,
                        bool previewing, const SongCard* song, SongScan scan)
{
    const auto& p = ctx.palette;
    const float cy = ry + kRowH / 2;
    dl.fill({kX, ry, kW, kRowH}, zebra % 2 == 0 ? p.surface2 : p.surface1);
    if (focused)
    {
        draw::selectedRow(dl, p, {kX, ry, kW, kRowH});
        dl.fill({kX, ry, 3, kRowH}, p.accent);
    }
    if (r.kind == TreeRowModel::Kind::Message)
    {
        dl.text(kX + kW / 2, CapMid{cy}, Align::Centre, TextStyleId::Body, r.disabled ? p.text3 : p.text2, r.name);
        return;
    }
    const auto style = focused ? TextStyleId::Title : TextStyleId::ValueS;
    char fit[512];
    if (r.kind == TreeRowModel::Kind::File)
    {
        const bool art = song && song->cover.pixels;
        const bool playing = focused && previewing;
        const auto ink = r.assigned ? p.accent : (r.disabled ? p.text3 : p.text1);
        if (art)
            dl.image({kCoverX, ry, kRowH, kRowH}, song->cover);
        else
        {
            dl.fill({kCoverX, ry, kRowH, kRowH}, p.surface3);
            fileIcon(dl, kCoverX + kRowH / 2 - 10, cy - 10, r.assigned ? p.accent : p.text2);
        }
        constexpr float x = kLabelX;
        const auto label = [&](std::string_view text, float pos, float y, float room, TextStyleId font,
                               std::uint32_t color, bool name = false) {
            if (room <= 0 || text.empty())
                return;
            if (focused && name && ctx.scrollNames)
                return TrackTile::drawName(dl, ctx, pos, y + capMidAboveCentre(font), room, font, color, text);
            dl.text(pos, CapMid{y}, Align::Left, font, color,
                    TrackTile::middleTruncate(text, room, font, ctx.measure, fit, sizeof fit), 0, {pos, pos + room});
        };
        const bool titled = song && ! song->info.title.empty();
        const bool artist = song && ! song->info.artist.empty();
        const bool tagged = r.music != nullptr;
        const bool timed = r.seconds > 0 && r.seconds < 360000;
        const float right = (tagged ? kTitleEnd : timed || playing || r.usb ? 1110.0f : 1232.0f) - (r.assigned ? 32 : 0);
        const bool scanning = ! scan.alias.empty() && scan.alias == r.alias;
        const bool detail = scanning || artist || titled || ! r.value.empty();
        label(titled ? std::string_view(song->info.title) : r.name, x, cy - (detail ? 14 : 0), right - x,
              style, ink, true);
        if (detail)
        {
            const auto secondary = artist ? std::string_view(song->info.artist) : titled ? r.name : r.value;
            const bool path = ! r.value.empty() && (artist || titled);
            float room = right - x;
            if (scanning)
            {
                const std::string_view status = scan.held ? "SCAN PAUSED" : "ANALYZING";
                const float w = textW(ctx, TextStyleId::Label, status) + 20;
                dl.fill({right - w, cy + 3, w, 26}, scan.held ? p.warn : p.accent, tk::radiusXs);
                dl.text(right - w / 2, CapMid{cy + 16}, Align::Centre, TextStyleId::Label, p.onAccent, status);
                room -= w + 12;
            }
            const float width = room * (path ? 0.48f : 1.0f);
            label(secondary, x, cy + 16, width, TextStyleId::Body, p.text2, titled && ! artist);
            if (path)
                label(r.value, x + width + 12, cy + 16, room - width - 12, TextStyleId::Caption, p.text2);
        }
        if (r.assigned)
            glyph::draw(dl, glyph::Kind::Check, right + 6, cy - 8, tk::sizeIconS, p.accent);
        if (tagged)
            dl.fill({kDivider, ry, 1.6f, kRowH}, theme::withOpacity(p.text2, focused ? 0.52f : 0.28f));
        if (tagged && r.disabled)
            dl.text((kBpmCentre + kKeyCentre) / 2, CapMid{cy}, Align::Centre, TextStyleId::Label, p.warn, "UNREADABLE");
        else if (tagged)
        {
            const auto& music = *r.music;
            const auto missing = music.complete() ? "—" : "...";
            const auto field = [&](float centre, std::string_view value, std::uint32_t colour) {
                dl.text(centre, CapMid{cy}, Align::Centre, TextStyleId::Value,
                        value.empty() ? p.text3 : colour, value.empty() ? missing : value);
            };
            FixedText<12> plays;
            plays.format("%u", static_cast<unsigned>(r.plays));
            const auto color = r.played ? p.play : p.text2;
            if (r.played)
            {
                dl.fill({kPlaysCentre - 45, cy - 34, 90, 21}, p.play, tk::radiusXs);
                dl.text(kPlaysCentre, CapMid{cy - 23.5f}, Align::Centre, TextStyleId::Label, p.bg, "PLAYED");
            }
            dl.text(kPlaysCentre, CapMid{cy}, Align::Centre,
                    r.plays > 99999 ? TextStyleId::Caption : TextStyleId::ValueS, color, plays.view());
            const auto bpm = music.bpmLabel();
            const std::string_view tempo(bpm.data());
            field(kBpmCentre, tempo.substr(0, tempo.find(' ')), p.accent);
            const auto key = music.keyName();
            FixedText<12> value;
            if (! key.empty())
                value.format("%s%.*s", music.estimatedKey ? "~" : "", static_cast<int>(key.size()), key.data());
            field(kKeyCentre, value.view(), p.text1);
        }
        if (timed)
        {
            const int seconds = static_cast<int>(r.seconds + 0.5f);
            FixedText<24> time;
            time.format("%d:%02d", seconds / 60, seconds % 60);
            dl.text(1236, CapMid{cy - (r.usb || playing ? 14 : 0)}, Align::Right, TextStyleId::ValueS, ink, time.view());
        }
        if (playing || r.usb)
            dl.text(1236, CapMid{cy + (timed ? 16 : 0)}, Align::Right, TextStyleId::Caption, playing ? p.play : p.text2,
                    playing ? (r.usb ? "USB  PREVIEW" : "PREVIEW") : "USB");
        return;
    }
    const float ix = kX + 24 + 24 * static_cast<float>(std::min(r.level, 10));
    if (r.level > 0)
    {
        draw::vline(dl, ix - 14, std::max(kRowY0, ry), std::max(kRowY0, cy), p.borderStrong);
        draw::hline(dl, ix - 14, ix - 4, cy, p.borderStrong);
    }
    const bool open = r.kind == TreeRowModel::Kind::OpenFolder;
    dl.text(ix - 2, cy, Align::Right, TextStyleId::Body, p.text3, open ? "\xE2\x96\xBE" : "\xE2\x96\xB8");
    folderIcon(dl, ix + 2, cy - 11, open, p.text2);
    const float badgeWidth = r.badge.empty() ? 0 : textW(ctx, TextStyleId::Caption, r.badge) + 16;
    const float countWidth = r.value.empty() ? 0 : textW(ctx, TextStyleId::Caption, r.value) + 20;
    const float room = kX + kW - 16 - (ix + 32) - (r.badge.empty() ? 0 : badgeWidth + 12) - countWidth;
    const auto name = TrackTile::middleTruncate(r.name, room, style, ctx.measure, fit, sizeof fit);
    dl.text(ix + 32, CapMid{cy}, Align::Left, style, r.disabled ? p.text3 : p.text1, name);
    if (! r.value.empty())
        dl.text(kX + kW - 20, CapMid{cy}, Align::Right, TextStyleId::Caption, p.text3, r.value);
    if (! r.badge.empty())
    {
        const float bx = ix + 32 + textW(ctx, style, name) + 12;
        dl.fill({bx, cy - 11, badgeWidth, 22}, p.surface3, tk::radiusXs);
        dl.text(bx + badgeWidth / 2, CapMid{cy}, Align::Centre, TextStyleId::Caption, p.text2, r.badge);
    }
}

void ListTable::draw(DrawList& dl, const UiContext& ctx, const ListTableModel& m)
{
    const auto& p = ctx.palette;
    draw::plotPanel(dl, p, kPanel, tk::radiusM);
    const int count = static_cast<int>(m.rows.size());
    for (int i = 0; i < kVisible + (m.rowOffset > 0); ++i)
    {
        const float ry = kRowY0 + kRowH * static_cast<float>(i) - m.rowOffset;
        const int k = m.first + i;
        if (k >= count)
        {
            if (! p.driftos)
                dl.fill({kX, ry, kW, kRowH}, i % 2 == 0 ? p.surface2 : p.surface1);
            continue;
        }
        auto row = m.rows[static_cast<std::size_t>(k)];
        if (m.folderCount && (row.kind == TreeRowModel::Kind::OpenFolder || row.kind == TreeRowModel::Kind::ClosedFolder))
            row.value = m.folderCount(k);
        const auto song = m.song && row.kind == TreeRowModel::Kind::File && ! row.disabled
                              ? m.song(k, k == m.focused) : nullptr;
        drawRow(dl, ctx, ry, k, row, k == m.focused, m.previewing, song.get(), m.scan);
        if (k == m.loadingRow && m.loading >= 0) // inline load progress, never blocking (UID-686)
        {
            constexpr float width = kTitleEnd - kLabelX;
            dl.fill({kLabelX, ry + kRowH - 8, width, 4}, p.surface3, 2);
            dl.fill({kLabelX, ry + kRowH - 8, std::max(4.0f, width * std::min(1.0f, m.loading)), 4}, p.accent, 2);
        }
    }
    // The fixed header and knob strip mask the two partial rows. The maximum overhang
    // is one row (12 canvas pixels more than the header).
    if (m.rowOffset > 0)
    {
        dl.fill({kX, kRowY0 - kRowH, kW, kRowH}, p.bg);
        dl.fill({kX, kRowY0 + kVisible * kRowH, kW, kRowH}, p.bg);
    }
    dl.fill({kX, kSort.y, kW, kSort.h}, p.surface2, tk::radiusM);
    dl.fill({kX, kRowY0 - 12, kW, 12}, p.surface2);
    const auto titleStyle = p.driftos ? TextStyleId::Value : TextStyleId::Title;
    const float headerEnd = m.musicColumns ? kDivider : kSort.x;
    const float freeSpaceRight = m.sortable ? headerEnd - (m.loading >= 0 ? 116 : 20) : kX + kW - 80;
    const float titleX = kX + 24;
    const float freeWidth = textW(ctx, TextStyleId::Label, m.freeSpace);
    const float monitorWidth = m.monitor.empty() ? 0 : 24 + textW(ctx, TextStyleId::Label, m.monitor);
    // Stack longer analysis messages and link status inside the title area.
    const float titleWidth = textW(ctx, titleStyle, m.title);
    const bool stack = m.linkSend || (m.musicColumns && titleWidth + monitorWidth + freeWidth + 24 > freeSpaceRight - titleX);
    const float room = freeSpaceRight - titleX - monitorWidth - (stack ? 0 : freeWidth + 24);
    char fit[512];
    const auto title = titleWidth <= room ? m.title : TrackTile::middleTruncate(m.title, room, titleStyle, ctx.measure, fit, sizeof fit);
    const CapMid line{stack ? 169.0f : 184.0f};
    dl.text(titleX, line, Align::Left, titleStyle, p.text1, title);
    if (! m.monitor.empty())
    {
        const float shown = titleWidth <= room ? titleWidth : textW(ctx, titleStyle, title);
        dl.text(titleX + shown + 24, line, Align::Left, TextStyleId::Label,
                m.monitor == "PHONES" ? p.accent : p.warn, m.monitor);
    }
    if (stack)
        dl.text(titleX, CapMid{200}, Align::Left, TextStyleId::Label, p.text2, m.freeSpace);
    else
        dl.text(freeSpaceRight, line, Align::Right, TextStyleId::Label, p.text2, m.freeSpace);
    if (m.musicColumns)
    {
        dl.fill({kDivider, kSort.y, 1.6f, kSort.h}, theme::withOpacity(p.text2, 0.28f));
        const auto heading = [&](float centre, std::string_view name) {
            dl.text(centre, CapMid{184}, Align::Centre, TextStyleId::BodyStrong, p.text2, name);
        };
        heading(kBpmCentre, "BPM");
        heading(kKeyCentre, "KEY");
        heading(kPlaysCentre, "PLAYS");
        dl.fill({kX, kRowY0 - 1.6f, kW, 1.6f}, p.borderStrong);
    }
    if (m.sortable)
    {
        FixedText<32> sort;
        sort.format("SORT   %.*s", static_cast<int>(m.sort.size()), m.sort.data());
        Button::draw(dl, ctx, m.musicColumns ? kMusicSort : kSort,
                     {.label = sort.view(), .style = ButtonStyle::Primary});
    }
    else
        dl.text(kX + kW - 24, CapMid{184}, Align::Right, TextStyleId::Caption, p.text2, m.sort);
    if (count > kVisible)
        Scrollbar::draw(dl, ctx, {kX + kW - 8, kRowY0 + 4, 4, kRowH * kVisible - 8},
                        {static_cast<float>(count), static_cast<float>(kVisible), static_cast<float>(m.first) + m.rowOffset / kRowH});
}
} // namespace gui
