// One performance surface for the four mixer channels.
#include "gui/core/Feeds.h"
#include "gui/core/Layout.h"
#include "gui/core/PerformanceLayout.h"
#include "gui/core/Touch.h"
#include "gui/screens/Screens.h"
#include "gui/screens/TrackInfo.h"
#include "gui/screens/effects/ChainScreens.h"
#include "gui/screens/mixer/MixerView.h"
#include "gui/screens/mixer/MutedDeck.h"
#include "gui/screens/trackmenu/DeckView.h"
#include "gui/screens/xfader/XfaderView.h"
#include "gui/theme/CloudPop.h"
#include "gui/theme/Draw.h"
#include "gui/theme/HeadphoneCue.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/ContextBar.h"
#include "gui/widgets/DeckIndicator.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <string_view>

namespace gui::screens
{
namespace
{
using Kind = hal::ControlEvent::Kind;
namespace grid = layout::performance;
constexpr float kDeckTop = layout::contentTop - 4 * touch::kToCanvas;
constexpr float kHeader = 72, kGap = 3;
constexpr int kControls = 59;
constexpr int kButtonSplit = (kControls + grid::width) / 2;
constexpr float kBody = kDeckTop + kHeader;
constexpr float kWaveBase = kBody + 47, kWaveHeight = 40;
// Size the EQ and both 63-pixel button rows in panel pixels.
constexpr int kEqRow = 194, kEqHeight = 28, kKeyHeight = 63;
constexpr int kCueRow = kEqRow + kEqHeight;
constexpr int kEndRow = kCueRow + 2 * kKeyHeight;
constexpr float kEqTop = kEqRow * grid::px;
constexpr float kCueTop = kCueRow * grid::px;
constexpr float kFxTop = (kCueRow + kKeyHeight) * grid::px;
constexpr float kEnd = kEndRow * grid::px;
constexpr float kActionTop = (kEndRow + 2) * grid::px;
constexpr float kActionBottom = grid::consoleActionBottom;
static_assert(kDeckTop > layout::bodyY && kEnd < kActionTop);
constexpr float kTop = kBody + 16, kBottom = kEnd - 17;
constexpr RectF card(int t)
{
    return grid::rect(t - 1, 0, grid::width, kDeckTop, kEnd);
}
constexpr RectF stripBounds(float x) { return {x, kBody, kControls * grid::px - kGap, kEnd - kBody}; }
constexpr RectF waveBounds(int column)
{
    return grid::rect(column, kControls, grid::width, kBody, kEqTop - kGap);
}
enum Key { Phones, Filter, Fx, Sync, Load };
constexpr RectF button(int column, Key key)
{
    // Adjacent faces share an edge. Touches on it belong to the right or lower key.
    switch (key)
    {
    case Phones: return grid::rect(column, kControls, kButtonSplit, kCueTop, kFxTop);
    case Filter: return grid::rect(column, kButtonSplit, grid::width, kCueTop, kFxTop);
    case Fx: return grid::rect(column, kControls, kButtonSplit, kFxTop, kEnd);
    case Sync: return grid::rect(column, kButtonSplit, grid::width, kFxTop, kEnd);
    case Load: return grid::rect(column, grid::split, grid::width, kDeckTop, kBody);
    }
    return {};
}
static_assert(button(0, Filter).x == button(0, Phones).x + button(0, Phones).w);
static_assert(button(0, Fx).y == button(0, Filter).y + button(0, Filter).h);
static_assert(button(0, Sync).x == button(0, Fx).x + button(0, Fx).w);
enum Action { Source, MidiSeq, Input, Fader, Master, Xy, Waves, ActionCount };

// Pack the row from both edges. The fader takes everything between EXT and MASTER.
constexpr auto kActionRects = [] {
    constexpr int side = grid::sideWidth;
    constexpr int master = 105;
    constexpr int span = grid::left.back() + grid::width - grid::left.front();
    constexpr int fader = span - master - 5 * side - (ActionCount - 1) * grid::keyGap;
    constexpr int widths[] = {side, side, side, fader, master, side, side};
    static_assert(std::size(widths) == ActionCount && fader >= master);
    std::array<RectF, ActionCount> keys{};
    int x = grid::left.front();
    for (std::size_t i = 0; i < keys.size(); ++i)
    {
        const float bottom = i == Source || i == MidiSeq ? grid::deckKeyEndRow * grid::px : kActionBottom;
        keys[i] = grid::bounds(x, x + widths[i], kActionTop, bottom);
        x += widths[i] + grid::keyGap;
    }
    return keys;
}();

// The same native pixel starts both the ink and the touch target on each row of the cut.
constexpr int seqEdge(int row)
{
    return grid::seqLeft + std::max(0, row + 1 - (grid::deckKeyEndRow - grid::seqCorner));
}

void cutSeqCorner(DrawList& dl, const tokens::Palette& p)
{
    constexpr float px = grid::px;
    if (p.cloudPop) // the round glass already clears the corner
        return;
    const DrawList::Together corner(dl);
    for (int row = grid::deckKeyEndRow - grid::seqCorner; row < grid::deckKeyEndRow; ++row)
    {
        const float edge = static_cast<float>(seqEdge(row)) * px;
        const float y = static_cast<float>(row) * px;
        dl.fill({grid::seqLeft * px, y, edge - grid::seqLeft * px, px}, p.bg);
        if (! p.noir)
            dl.fill({edge, y, px, px}, p.border);
    }
}

constexpr float marker(float volume) { return kBottom - (kBottom - kTop) * volume / 127.0f; }

void crossfaderKey(DrawList& dl, const tokens::Palette& p, RectF r, const XfaderView* xf)
{
    const bool enabled = xf && xf->enabled;
    const float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    draw::controlFace(dl, p, r, p.surface2, tokens::radiusS);
    dl.text(cx, CapMid{cy - 17}, Align::Centre, TextStyleId::Caption, p.text2, enabled ? "XFADER" : "XFADER OFF");
    const float y = cy + 13;
    dl.text(r.x + 18, CapMid{y}, Align::Centre, TextStyleId::Label, p.accent, "A");
    dl.text(r.right() - 18, CapMid{y}, Align::Centre, TextStyleId::Label, p.warn, "B");
    const float left = r.x + 34, travel = r.w - 68;
    dl.fill({left, y - 2, travel, 4}, p.borderStrong, 2);
    dl.fill({cx - 1, y - 8, 2, 16}, p.text3);
    if (enabled)
        dl.fill({left + travel * std::clamp(xf->pos, 0.0f, 1.0f) - 6, y - 14, 12, 28}, p.text1, 3);
}

void meter(DrawList& dl, const UiContext& ctx, const EngineFeeds::Level& level, RectF r)
{
    const auto& p = ctx.palette;
    for (int c = 0; c < 2; ++c)
    {
        const float db = level.db[c];
        const float y = r.y + static_cast<float>(c) * 11;
        dl.fill({r.x, y, r.w, 8}, p.bg, 2);
        const float lit = std::clamp((db + 54.0f) / 60.0f, 0.0f, 1.0f);
        if (lit > 0)
            dl.fill({r.x, y, r.w * lit, 8}, db >= 0 ? p.warn : p.accent, 2);
    }
}

void timeline(DrawList& dl, const UiContext& ctx, const DeckView& song, int column, std::uint32_t ink)
{
    const auto& p = ctx.palette;
    const auto wave = waveBounds(column);
    // One background for the waveform and EQ, tucked under the rounded fader edge.
    constexpr float join = kGap + 4;
    dl.fill({wave.x - join, wave.y, wave.w + join, kCueTop - wave.y},
            p.cloudPop ? theme::withOpacity(p.surface1, 0.54f) : p.bg);
    dl.fill({wave.x, wave.bottom(), wave.w, kGap}, p.surface1);
    if (! song.ready())
    {
        const auto text = song.plugin ? "EDIT PLUGIN" : song.sample ? "EDIT SAMPLE" : song.line ? "LIVE INPUT" : song.state == DeckView::State::Failed ? "READ ERROR" :
                          song.state == DeckView::State::Loading ? "LOADING" : "EMPTY";
        dl.text(wave.x + wave.w / 2, CapMid {kWaveBase}, Align::Centre, TextStyleId::Label, p.text2, text);
        return;
    }
    constexpr int columns = static_cast<int>(waveBounds(0).w - 8) / 2;
    constexpr float span = 2 * columns;
    const float start = wave.x + 4;
    const float head = start + span * song.fraction();
    if (const auto* peaks = song.wave.whole)
    {
        // Batch nearby bars, keeping damage local when a playhead passes a column.
        constexpr int group = 12;
        for (int offset = 0; offset < columns; offset += group)
        {
            const DrawList::Together bars(dl);
            const int limit = std::min(columns, offset + group);
            for (int i = offset; i < limit; ++i)
            {
                const auto first = i * DeckView::Wave::kWhole / columns;
                const auto end = (i + 1) * DeckView::Wave::kWhole / columns;
                unsigned sum = 0, peak = 0;
                for (int j = first; j < end; ++j)
                {
                    const auto v = peaks[j].load(std::memory_order_relaxed);
                    const unsigned level = (v & 255u) + ((v >> 8) & 255u) + ((v >> 16) & 255u);
                    sum += level;
                    peak = std::max(peak, level);
                }
                const float h = std::min(kWaveHeight, 2.0f + static_cast<float>(peak + 3 * sum / (end - first)) * 0.049f);
                const float at = start + 2 * static_cast<float>(i);
                dl.fill({at, kWaveBase - h, 2, h}, at < head ? p.text3 : ink);
            }
        }
    }
    if (song.length > 0)
    {
        const auto at = [&](double t) { return start + span * static_cast<float>(t / song.length); };
        for (const auto cue : song.hotCues)
            if (cue >= 0 && cue < song.length)
                dl.fill({at(cue), kBody + 1, 4, 7}, p.warn);
        if (song.loop.active)
            dl.fill({at(song.loop.in), kBody + 43, std::max(3.0f, at(song.loop.out) - at(song.loop.in)), 5}, p.warn);
        if (song.loop.returning >= 0)
            dl.fill({at(song.loop.returning), kBody + 1, 3, 47}, p.accent);
        if (song.loop.active || song.loop.pending() || song.loop.slip)
        {
            FixedText<24> label;
            if (song.loop.active && song.beat > 0)
                label.format("%s %.3g", song.loop.slip ? "SLIP" : "LOOP", (song.loop.out - song.loop.in) / song.beat);
            else
                label.set(song.loop.pending() ? "SET OUT" : song.loop.slip ? "SLIP" : "LOOP");
            const float left = song.fraction() < 0.5f ? start + span - 93 : start;
            dl.fill({left, kBody + 1, 93, 22}, p.bg, 3);
            dl.text(left + 46, CapMid {kBody + 12}, Align::Centre, TextStyleId::Caption, p.warn, label.view());
        }
    }
    dl.fill({head - 3, kBody + 1, 6, 47}, p.bg);
    dl.fill({head - 1, kBody + 1, 3, 47}, p.text1);
    const int beat = song.beatOfBar(song.seconds);
    constexpr float beatStep = (span + 4) / 4;
    for (int i = 0; i < 4; ++i)
        dl.fill({start + beatStep * static_cast<float>(i), kBody + 53, beatStep - 4, 8}, beat == i ? ink : p.surface3, 2);
    const int left = static_cast<int>(std::ceil(std::max(0.0, song.length - song.seconds)));
    FixedText<32> time, bpm;
    time.format("-%02d:%02d", left / 60, left % 60);
    if (! song.error.empty())
        bpm.set("READ ERROR");
    else if (song.waiting)
        bpm.set("BUFFERING");
    else if (song.bpm() > 0)
        bpm.format("%.1f BPM", song.bpm());
    else
        bpm.set(song.searching ? "ANALYSING" : "FREE");
    constexpr float timeWidth = 85;
    const auto status = fitStyle(ctx.measure, {TextStyleId::BodyStrong, TextStyleId::Label}, bpm.view(), span - timeWidth - 4);
    dl.text(start, CapMid {kBody + 79}, Align::Left, TextStyleId::BodyStrong, left <= 30 ? p.warn : p.text1,
            time.view(), 0, {start, start + timeWidth});
    dl.text(start + span, CapMid {kBody + 79}, Align::Right, status,
            ! song.error.empty() || song.waiting ? p.warn : song.sync ? p.accent : p.text1, bpm.view(), 0,
            {start + timeWidth + 4, start + span});
}

void xyBadge(DrawList& dl, const tokens::Palette& p, bool side, float cx, float cy, bool deck, bool master)
{
    const auto colour = deck ? p.play : p.warn;
    if (! side)
    {
        // MUTED, THRU and output pairs leave room only for the letters.
        if (deck && master)
        {
            dl.text(cx, CapMid {cy}, Align::Right, TextStyleId::Caption, p.play, "X");
            dl.text(cx, CapMid {cy}, Align::Left, TextStyleId::Caption, p.warn, "Y");
        }
        else
            dl.text(cx, CapMid {cy}, Align::Centre, TextStyleId::Caption, colour, "XY");
        return;
    }
    if (deck && master)
    {
        // Square the seam between the rounded halves under the X and Y.
        dl.fill({cx - 16, cy - 11, 20, 22}, p.play, 4);
        dl.fill({cx, cy - 11, 16, 22}, p.warn, 4);
        dl.fill({cx, cy - 11, 4, 22}, p.warn);
    }
    else
        dl.fill({cx - 16, cy - 11, 32, 22}, colour, 4);
    dl.text(cx, CapMid {cy}, Align::Centre, TextStyleId::Label, p.bg, "XY");
}

void channelEq(DrawList& dl, const UiContext& ctx, ScreenHost& host, int track, std::uint32_t ink)
{
    constexpr std::string_view names[] = {"LOW", "MID", "HIGH"};
    constexpr float px = grid::px;
    constexpr int step = (grid::width - kControls) / 3;
    constexpr int extent = step / 2 - 5; // four pixels of padding and half of the centre mark
    const auto r = grid::rect(host.state().deckOrder.slotOf(track) - 1, kControls, grid::width, kEqTop, kCueTop);
    constexpr float y = (kCueRow - 8) * px;
    const auto& p = ctx.palette;
    const auto flatText = theme::mix(p.bg, p.text2, 0.64f);
    const auto flatRail = theme::mix(p.bg, p.border, 0.55f);
    for (std::size_t i = 0; i < std::size(names); ++i)
    {
        // Keep the EQ visible under SHIFT. Round in panel pixels so even 0.5 dB lights a segment.
        const float db = trackParam(host, kPerformanceStrip.columns[i + 1], track);
        const float gain = std::round(std::clamp(db / 15.0f, -1.0f, 1.0f) * extent) * px;
        const float x = r.x + (static_cast<float>(i) + 0.5f) * step * px;
        const bool active = gain != 0;
        dl.text(x, CapMid {r.y + 8 * px}, Align::Centre, TextStyleId::BodyStrong,
                active ? p.text1 : flatText, names[i]);
        dl.fill({x - (extent + 1) * px, y - 3 * px, 2 * (extent + 1) * px, 6 * px}, active ? p.border : flatRail);
        dl.fill({x - px, y - 5 * px, 2 * px, 10 * px}, active ? p.text2 : flatText);
        if (active)
            dl.fill({gain < 0 ? x - px + gain : x + px, y - 4 * px, std::abs(gain), 8 * px}, ink);
    }
}

class Console final : public Widget
{
public:
    explicit Console(ScreenHost* host) : host_(host) {}
    RectF bounds() const noexcept override
    {
        constexpr auto area = layout::bodyRects(BodyTemplate::Full).content;
        return {area.x, kDeckTop, area.w, kActionBottom - kDeckTop};
    }
    bool dirty(double now) const override { return now < painted_ || now - painted_ >= 40; }

    void build(DrawList& dl, const UiContext& ctx) const override
    {
        painted_ = ctx.nowMs;
        if (! host_)
            return;
        if (ctx.palette.cloudPop)
        {
            theme::cloud::Panels panels;
            for (int i = 1; i <= base::kDecks; ++i)
                panels.add(card(i), theme::cloudPadRadius);
            for (const auto& key : kActionRects)
                panels.add(key, draw::cloudRadius(key, tokens::radiusS));
            panels.draw(dl, ctx.palette.onAccent);
        }
        const auto* decks = host_->viewAs<DeckOverview>(kDeckOverview);
        const DeckView empty;
        const auto quiet = mutedDeckPalette(ctx.palette);
        const UiContext mutedControls {quiet, ctx.measure, ctx.nowMs, ctx.focus};
        const bool external = trackFlag(*host_, "routing.assign", 1);
        const auto* mixer = host_->viewAs<MixerView>("mixer");
        const int line = mixer ? mixer->line.route : 0;
        const auto* xf = host_->viewAs<XfaderView>(kXfaderView);
        for (int t = 1; t <= base::kDecks; ++t)
        {
            const auto index = static_cast<std::size_t>(t - 1);
            const auto& d = decks ? (*decks)[index] : empty;
            const bool muted = host_->state().tracks[index].muted;
            const auto& controls = muted ? mutedControls : ctx;
            const auto& p = controls.palette;
            const int slot = host_->state().deckOrder.slotOf(t);
            const auto r = card(slot);
            const float x = r.x;
            const auto ink = muted ? p.text1 : theme::trackColour(p, padColour(*host_, t), false);
            const bool selected = host_->state().selectedTrack == t;
            if (! p.cloudPop)
                dl.fill(r, p.surface1, 4);
            const auto load = button(slot - 1, Load);
            const bool art = d.song && d.song->cover.pixels;
            if (art)
                dl.image({x, r.y, kHeader, kHeader}, muted ? greyCovers_[index].get(*d.song) : d.song->cover,
                         muted ? theme::withOpacity(p.surface1, 0.60f) : p.surface1);
            const float left = x + (art ? kHeader + 5 : 8);
            const float right = load.x - 5;
            dl.fill({left, r.y + 9, 6, 18}, ink, 2);
            FixedText<24> label;
            if (d.line || d.plugin || d.sample)
            {
                label.format("%s %d", d.line ? "IN" : d.plugin ? "PLUG" : "SMPL", t);
                dl.text(left + 12, CapMid {r.y + 18}, Align::Left, TextStyleId::Caption, p.text1, label.view());
            }
            else
            {
                label.format("%d", t);
                dl.text(left + 12, CapMid {r.y + 18}, Align::Left, TextStyleId::Value, p.text1, label.view());
                if (d.ready() || d.waiting)
                    DeckIndicator {d.playing, d.waiting, d.cueing}.draw(dl, p, left + 46, r.y + 18);
            }
            const auto bit = 1u << (t - 1);
            const bool pfl = mixer && (mixer->cue.pads & bit) != 0;
            const bool assigned = mixer && (mixer->filterDecks & bit);
            const bool side = ! muted && ! external && xf && xf->enabled;
            if (side)
            {
                const bool b = (xf->groupB & bit) != 0;
                dl.text(right, CapMid {r.y + 18}, Align::Right, TextStyleId::Title, b ? p.warn : p.accent, b ? "B" : "A");
            }
            else
            {
                if (muted)
                    label.set("MUTED");
                else if (external)
                    label.format("OUT %d-%d", t * 2 - 1, t * 2);
                else
                    label.set("THRU");
                dl.text(right, CapMid {r.y + 18}, Align::Right, TextStyleId::Caption, muted ? p.rec : p.text2, label.view());
            }
            const bool deckHeld = (host_->feeds().deckXyHeld() & bit) != 0;
            const bool masterHeld = (host_->feeds().masterXyHeld() & bit) != 0;
            if (deckHeld || masterHeld)
                xyBadge(dl, ctx.palette, side, side ? right - 40 : left + (art ? 68 : 90), r.y + 18, deckHeld, masterHeld);
            const auto emptyName = d.plugin ? "Select plugin" : d.sample ? "No sample" : "No song";
            const auto title = d.song && ! d.song->info.title.empty() ? std::string_view(d.song->info.title)
                                                                      : d.name.empty() ? emptyName : d.name;
            const float room = right - left;
            const bool compactTitle = p.cloudPop || (ctx.measure && ctx.measure(TextStyleId::DeckTitle, title) > room);
            const auto style = compactTitle ? TextStyleId::Title : TextStyleId::DeckTitle;
            // When scrolling is off, shorten the middle of the name so the identifying suffix stays visible.
            if (selected || ! ctx.scrollNames)
                TrackTile::drawName(dl, ctx, left, r.y + 50, room, style, p.text1, title);
            else
                dl.text(left, r.y + 50, Align::Left, style, p.text1, title, 0, {left, right});
            Button::draw(dl, controls, load, {d.line ? "IN 1-2" : d.plugin ? "PICK" : "LOAD", ButtonStyle::Plain});
            timeline(dl, controls, d, slot - 1, ink);
            strip(dl, controls, t, x, selected, ink);
            channelEq(dl, controls, *host_, t, ink);
            const auto activeLabel = p.cloudPop ? p.onAccent : p.bg;
            const auto cue = theme::activeCueKey(p, muted, activeLabel);
            const auto key = [&](Key which, std::string_view text, bool on, std::uint32_t colour, std::uint32_t labelInk) {
                const auto b = button(slot - 1, which);
                draw::controlFace(dl, p, b, on ? colour : p.surface2, tokens::radiusS);
                dl.text(b.x + b.w / 2, CapMid {b.y + b.h / 2}, Align::Centre, controlLabelStyle(ctx, text, b.w),
                        on ? labelInk : p.text1, text);
            };
            key(Phones, "HP CUE", pfl, cue.face, cue.label);
            key(Filter, "FILTER", assigned && mixer->filterActive, p.accent, activeLabel);
            key(Fx, "FX", false, p.accent, activeLabel);
            if (d.plugin)
            {
                FixedText<16> status; // lint-ok: text size
                if (d.syncDeck > 0)
                    status.format("DECK %d", d.syncDeck);
                else if (d.sync)
                    status.set("ARMED");
                Button::draw(dl, controls, button(slot - 1, Sync),
                             {.label = "SYNC", .style = d.sync ? ButtonStyle::Primary : ButtonStyle::Plain,
                              .line2 = status.view()});
            }
            else if (d.sample)
                Button::draw(dl, controls, button(slot - 1, Sync), {"SEQ", ButtonStyle::Plain});
            else if (d.line)
                Button::draw(dl, controls, button(slot - 1, Sync), {"LIVE", ButtonStyle::Primary});
            else
            {
                const bool takeTempo = host_->state().shift;
                Button::draw(dl, controls, button(slot - 1, Sync), {takeTempo ? "BPM" : "SYNC",
                    d.sync ? ButtonStyle::Primary : ButtonStyle::Plain, ! d.ready() ||
                    (takeTempo && (d.bpm() <= 0 || ! host_->state().syncBadge.empty()))});
            }
            // Continuous rules cover the rounded inner corners where the keys meet.
            const auto fx = button(slot - 1, Fx);
            const auto filter = button(slot - 1, Filter);
            constexpr float px = grid::px;
            if (! p.cloudPop)
            {
                dl.fill({fx.x, kFxTop - px, filter.right() - fx.x, 2 * px}, p.border);
                dl.fill({filter.x - px, kCueTop, 2 * px, kEnd - kCueTop}, p.border);
            }
            if (assigned && ! mixer->filterActive)
                dl.stroke(grid::inset(filter), p.accent, 2 * px);
            if (selected)
                dl.stroke(grid::inset(r), muted ? ctx.palette.text1 : ink, 2 * px,
                          p.cloudPop ? theme::cloudPadRadius - px : 4);
        }
        using Icon = glyph::Kind;
        const auto icon = [&](Action action, Icon symbol) {
            ContextBar::drawMenuKey(dl, ctx.palette, kActionRects[action], symbol);
        };
        const auto levels = [&](Action action, const EngineFeeds::Level& level) {
            const auto key = kActionRects[action];
            meter(dl, ctx, level, {key.x + 7, key.bottom() - 22, key.w - 14, 19});
        };
        // Both short labels fit at the deck number size in every theme.
        const auto shortcut = [&](Action action, std::string_view label, bool active = false) {
            const auto r = kActionRects[action];
            const auto& p = ctx.palette;
            const auto fill = active ? (p.driftos ? p.surface3 : p.accent) : p.surface2;
            draw::controlFace(dl, p, r, fill, tokens::radiusS);
            dl.text(r.x + r.w / 2, CapMid{r.y + r.h / 2}, Align::Centre, TextStyleId::Value,
                    active && ! p.driftos ? p.onAccent : p.text1, label);
        };
        icon(Source, Icon::Plug);
        shortcut(MidiSeq, "SEQ");
        cutSeqCorner(dl, ctx.palette);
        shortcut(Input, "EXT", line != 0);
        if (line == base::LineInput::kThru)
            levels(Input, host_->feeds().track(line));
        crossfaderKey(dl, ctx.palette, kActionRects[Fader], xf);
        Button::draw(dl, ctx, kActionRects[Master], {"MASTER", ButtonStyle::Plain});
        levels(Master, host_->feeds().master());
        icon(Xy, Icon::XyPad);
        icon(Waves, openPair() ? Icon::WavesTwo : Icon::WavesFour);
    }

    bool handle(const hal::ControlEvent& e, UiContext&) override
    {
        if (! host_)
            return false;
        const int selected = host_->state().selectedTrack;
        if (e.control == hal::Control::Selector && e.kind == Kind::Turn)
        {
            host_->selectTrack(host_->state().deckOrder.step(selected, e.value));
            return true;
        }
        if (e.control == hal::Control::SelectorPush && e.kind == Kind::Press)
            return host_->open(host_->state().shift ? "track.browse" : "track.menu");
        if (! touch::isTouch(e))
            return false;
        const auto x = touch::x(e), y = touch::y(e);
        if (e.value != touch::kDown)
        {
            if (e.value == touch::kUp || selected != fader_)
                fader_ = 0;
            else
                setFader(y);
            return true;
        }
        fader_ = 0;
        for (std::size_t i = 0; i < kActionRects.size(); ++i)
            if (contains(kActionRects[i], x, y))
            {
                if (i == MidiSeq && e.x < seqEdge(e.y))
                    return true;
                return activate(static_cast<Action>(i));
            }
        for (int t = 1; t <= base::kDecks; ++t)
        {
            const int slot = host_->state().deckOrder.slotOf(t);
            const auto r = card(slot);
            if (! contains(r, x, y))
                continue;
            host_->selectTrack(t);
            const auto* mixer = host_->viewAs<MixerView>("mixer");
            const bool line = mixer && mixer->line.route == t;
            const auto hit = [&](Key k) { return contains(button(slot - 1, k), x, y); };
            const auto* source = host_->viewAs<DeckView>(kDeckView);
            const bool instrument = source && (source->plugin || source->sample);
            const bool waveform = contains(waveBounds(slot - 1), x, y);
            const bool header = y < r.y + kHeader && ! hit(Load);
            if (instrument && (waveform || header))
                return host_->open("track.menu");
            if (source && source->plugin && hit(Sync))
                return host_->state().selectedTrack == t && host_->command({kPluginSyncKey, source->sync ? 0 : 1});
            if (source && source->sample && hit(Sync))
                return host_->open("track.sequence");
            if (line && hit(Sync))
                return host_->open("mixer.line");
            if (hit(Phones))
            {
                const auto hp = mixer ? mixer->cue : base::CueSelection{};
                host_->command({"mixer.setCue", hp.pads ^ (1 << (t - 1)), static_cast<int>(hp.input)});
            }
            else if (hit(Filter) && mixer)
            {
                const unsigned mask = mixer->filterDecks ^ (1u << (t - 1));
                if (std::popcount(mask) > 1 && trackFlag(*host_, "routing.assign", 1))
                    host_->showToast("Use INTERNAL for a filter group");
                else if (host_->command({"mixer.filter", static_cast<int>(mask)}))
                {
                    if (! mask)
                        host_->showToast("Filter cleared. ACTIVE targets the master");
                    else if (! mixer->filterActive)
                        host_->showToast("Filter assigned. Press ACTIVE to hear it");
                }
            }
            else if (hit(Fx))
                openBusChain(*host_, base::FxScope::Track);
            else if (hit(Load))
                host_->open(line ? "mixer.line" : source && source->plugin ? "plugin.select" : "track.browse");
            else if (hit(Sync))
            {
                const auto* song = host_->viewAs<DeckView>(kDeckView);
                if (song && song->ready())
                {
                    if (! host_->state().shift)
                        host_->command({kDeckSyncKey, song->sync ? 0 : 1});
                    else if (song->bpm() > 0 && host_->state().syncBadge.empty())
                        setTrackParam(*host_, "project.tempo", t, static_cast<float>(song->bpm()));
                }
            }
            else if (contains(stripBounds(r.x), x, y))
            {
                if (host_->state().selectedTrack == t)
                {
                    fader_ = t;
                    setFader(y);
                }
            }
            else if ((header && selected == t) || waveform)
            {
                const auto* song = host_->viewAs<DeckView>(kDeckView);
                if (line)
                    return host_->open("mixer.line");
                if (song && song->ready() && waveform)
                    host_->open(kDeckScreen);
                else
                    host_->open(song && ! song->ready() ? "track.browse" : "track.menu");
            }
            return true;
        }
        return false;
    }

private:
    bool openPair() const
    {
        const auto& ui = host_->state();
        return ui.twoWaves != ui.shift; // SHIFT opens the other layout directly.
    }
    bool activate(Action i)
    {
        switch (i)
        {
        case Source: return host_->open("track.type");
        case MidiSeq: return host_->open("track.sequence");
        case Input: return host_->open("mixer.line");
        case Fader: return host_->open("xfader");
        case Master: return openBusChain(*host_, base::FxScope::Master);
        case Xy: return host_->open("xyfx");
        case Waves: return host_->open(openPair() ? "waves.two" : "waves.four");
        default: return false;
        }
    }
    void strip(DrawList& dl, const UiContext& ctx, int t, float x, bool selected, std::uint32_t ink) const
    {
        const auto& p = ctx.palette;
        const float volume = trackParam(*host_, "track.volume", t);
        const float cap = marker(volume);
        dl.fill(stripBounds(x), p.cloudPop ? theme::withOpacity(p.surface1, 0.48f) : p.bg, 4);
        dl.fill({x + 33, kTop, 6, kBottom - kTop}, p.surface3, 3);
        for (int i = 0; i <= 12; ++i)
        {
            const float y = kTop + (kBottom - kTop) * static_cast<float>(i) / 12;
            const float w = i % 3 == 0 ? 14 : 7;
            dl.fill({x + 28 - w, y, w, 2}, p.borderStrong);
            dl.fill({x + 44, y, w, 2}, p.borderStrong);
        }
        dl.fill({x + 10, marker(100), 52, 3}, ink);
        const auto level = host_->feeds().track(t);
        for (int ch = 0; ch < 2; ++ch)
        {
            const float db = level.db[ch];
            const float left = x + 69 + 10 * static_cast<float>(ch);
            constexpr float top = kWaveBase - kWaveHeight + 2 * touch::kToCanvas;
            constexpr float bottom = kEnd - 2 * grid::px;
            constexpr float height = bottom - top;
            const auto lit = std::clamp((db + 54.0f) / 60.0f, 0.0f, 1.0f) * height;
            dl.fill({left, top, 7, height}, p.surface2, 2);
            if (lit > 0)
                dl.fill({left, bottom - lit, 7, lit}, db >= 0 ? p.warn : ink, 2);
        }
        const auto face = selected ? ink : p.text2;
        dl.fill({x + 6, cap - 15, 60, 30}, face, 4);
        FixedText<12> value;
        value.format("%d", static_cast<int>(volume));
        const auto number = p.cloudPop && selected && ink != p.text1 ? p.text1 : p.bg;
        dl.text(x + 36, CapMid {cap}, Align::Centre, TextStyleId::Label, number, value.view());
    }
    ScreenHost* host_;
    mutable double painted_ = -1e9;
    mutable std::array<MutedCover, base::kDecks> greyCovers_;
    int fader_ = 0;
    void setFader(float y)
    {
        const float position = std::clamp(y, kTop, kBottom);
        setTrackParam(*host_, "track.volume", fader_, std::round(127 * (kBottom - position) / (kBottom - kTop)));
    }
};

// One clock for the four decks. The source, channel and transmit settings use the same
// parameter providers as UTILITY, so switching screens cannot leave a second clock running.
// The line is patched at exactly one point. The fifth strip has its own level, independent of deck selection.
class LinePanel final : public Widget
{
public:
    explicit LinePanel(ScreenHost* host) : host_(host) {}
    RectF bounds() const noexcept override { return layout::bodyRects(BodyTemplate::Full).content; }
    bool dirty(double now) const override { return now < painted_ || now - painted_ >= 40; }

    void build(DrawList& dl, const UiContext& ctx) const override
    {
        painted_ = ctx.nowMs;
        const auto* m = view();
        if (! m)
            return;
        const auto line = m->line;
        const auto& p = ctx.palette;
        const bool thru = line.route == base::LineInput::kThru;
        const bool external = trackFlag(*host_, "routing.assign", 1);
        dl.fill({16, 152, 1248, 82}, p.surface1, 8);
        dl.text(38, CapMid {193}, Align::Left, TextStyleId::Title, p.text1, "STEREO IN 1-2");
        const auto note = external ? "Select a deck for its output pair. Track 5 needs INTERNAL." :
                          thru ? "Four players + stereo input to MASTER" :
                          line.route ? "The song stays loaded and paused. OFF restores its deck." :
                                       "Replace one player or add a fifth strip to MASTER.";
        dl.text(1240, CapMid {193}, Align::Right, TextStyleId::Body, p.text2, note);
        constexpr std::string_view routes[] = {"OFF", "DECK 1", "DECK 2", "DECK 3", "DECK 4", "5 THRU"};
        for (int i = 0; i <= base::LineInput::kThru; ++i)
            Button::draw(dl, ctx, destination(host_->state().deckOrder.slotOf(i)),
                         {routes[i], style(line.route == i), i == base::LineInput::kThru && external});
        dl.fill({16, 358, 1248, 160}, p.surface1, 8);
        const bool muted = thru ? line.mute : line.route && trackFlag(*host_, "track.mute", line.route);
        const int level = thru ? line.level :
                          line.route ? static_cast<int>(trackParam(*host_, "track.volume", line.route)) : 0;
        FixedText<48> name;
        if (line.route)
            name.format("%s   /   %s", thru ? "TRACK 5" : routes[line.route].data(), muted ? "MUTED" : "LIVE");
        else
            name.set("INPUT OFF");
        dl.text(38, CapMid {406}, Align::Left, TextStyleId::ValueS, muted ? p.warn : p.text1, name.view());
        if (line.route)
            meter(dl, ctx, host_->feeds().track(line.route), {38, 456, 330, 20});
        name.format("LEVEL   %d", level);
        dl.text(504, CapMid {438}, Align::Centre, TextStyleId::ValueS, p.text1, name.view());
        for (int i = 0; i < 3; ++i)
            Button::draw(dl, ctx, levelKey(i), {i == 0 ? "LEVEL -" : i == 1 ? "LEVEL +" : "MUTE",
                                                style(i == 2 && muted), ! line.route});
        Button::draw(dl, ctx, lower(0), {"HOME"});
        Button::draw(dl, ctx, lower(1), {"MASTER"});
        Button::draw(dl, ctx, lower(2), {"CUE IN 1-2", style(m->cue.input == base::CueInput::Stereo)});
        Button::draw(dl, ctx, lower(3), {"DEVICE CHAIN", ButtonStyle::Plain, ! line.route});
    }

    bool handle(const hal::ControlEvent& e, UiContext&) override
    {
        const auto* m = view();
        if (! m)
            return false;
        const auto line = m->line;
        if (e.control == hal::Control::Selector && e.kind == Kind::Turn)
            return adjust(line, e.value, false);
        if (! touch::isTouch(e))
            return false;
        if (e.value != touch::kDown)
            return true;
        const auto x = touch::x(e), y = touch::y(e);
        for (int i = 0; i <= base::LineInput::kThru; ++i)
            if (contains(destination(host_->state().deckOrder.slotOf(i)), x, y))
            {
                if (! host_->command({"mixer.line", i, line.level, line.mute}))
                    host_->showToast("Track 5 needs INTERNAL mixer mode");
                return true;
            }
        for (int i = 0; i < 3; ++i)
            if (contains(levelKey(i), x, y))
                return adjust(line, i == 0 ? -5 : 5, i == 2);
        if (contains(lower(0), x, y))
            host_->home();
        else if (contains(lower(1), x, y))
            return openBusChain(*host_, base::FxScope::Master);
        else if (contains(lower(2), x, y))
        {
            const auto source = m->cue.input == base::CueInput::Stereo ? base::CueInput::Off : base::CueInput::Stereo;
            host_->command({"mixer.setCue", m->cue.pads, static_cast<int>(source)});
        }
        else if (contains(lower(3), x, y) && line.route)
        {
            if (line.route == base::LineInput::kThru)
            {
                host_->state().rackSlot = base::FxSlot::Fx1;
                return host_->open(chain::kLine);
            }
            host_->selectTrack(line.route);
            return openBusChain(*host_, base::FxScope::Track);
        }
        return true;
    }

private:
    const MixerView* view() const { return host_ ? host_->viewAs<MixerView>("mixer") : nullptr; }
    static ButtonStyle style(bool on) { return on ? ButtonStyle::Primary : ButtonStyle::Plain; }
    static RectF destination(int i) { return {16 + 209 * static_cast<float>(i), 246, 203, 100}; }
    static RectF levelKey(int i) { return {636 + 209 * static_cast<float>(i), 378, 199, 120}; }
    static RectF lower(int i) { return {16 + 314 * static_cast<float>(i), 532, 306, 100}; }
    bool adjust(base::LineInput line, int delta, bool mute)
    {
        if (line.route == base::LineInput::kThru)
            return host_->command({"mixer.line", line.route, mute ? line.level : std::clamp(line.level + delta, 0, 127),
                                   mute ? ! line.mute : line.mute});
        if (line.route && mute)
            setTrackParam(*host_, "track.mute", line.route, trackFlag(*host_, "track.mute", line.route) ? 0.0f : 1.0f);
        else if (line.route)
            setTrackParam(*host_, "track.volume", line.route,
                          trackParam(*host_, "track.volume", line.route) + static_cast<float>(delta));
        return true;
    }
    ScreenHost* host_;
    mutable double painted_ = -1e9;
};

std::unique_ptr<Widget> makeLine(const ScreenSpec&, const BodyArgs& a)
{
    return std::make_unique<LinePanel>(a.host);
}

class SyncPanel final : public Widget
{
public:
    explicit SyncPanel(ScreenHost* host) : host_(host) {}
    RectF bounds() const noexcept override { return layout::bodyRects(BodyTemplate::Full).content; }
    bool dirty(double now) const override { return now < painted_ || now - painted_ >= 100; }
    void build(DrawList& dl, const UiContext& ctx) const override
    {
        if (! host_)
            return;
        painted_ = ctx.nowMs;
        const auto& state = host_->state();
        const auto& p = ctx.palette;
        const int source = value("midi.syncSource", 4);
        const auto& names = sources_;
        dl.text(24, 180, Align::Left, TextStyleId::BodyStrong, p.text2, "TEMPO SOURCE");
        int synced = 0;
        if (const auto* decks = host_->viewAs<DeckOverview>(kDeckOverview))
            for (const auto& deck : *decks)
                if (deck.ready() && deck.sync && ! deck.line)
                    ++synced;
        FixedText<40> count;
        count.format("%d DECK%s WITH SYNC ON", synced, synced == 1 ? "" : "S");
        dl.text(640, 180, Align::Centre, TextStyleId::BodyStrong, p.text1, count.view());
        dl.text(1250, 180, Align::Right, TextStyleId::Label, state.syncLost ? p.warn : p.accent,
                state.syncLost ? "CLOCK LOST" : names[source]);
        for (int i = 0; i < 5; ++i)
            drawKey(dl, ctx, i, names[i], source == i);
        constexpr std::string_view master[] = {"LINK AUTO", "LINK PLAYER 1", "LINK PLAYER 2", "LINK PLAYER 3", "LINK PLAYER 4"};
        constexpr std::string_view mode[] = {"LINK BPM", "LINK BEAT", "LINK BAR"};
        FixedText<32> port;
        const int input = std::max(1, value("midi.syncPort", 8));
        if (input <= 2)
            port.set(input == 1 ? "MIDI IN / DIN" : "MIDI IN / USB");
        else
            port.format("MIDI IN / %d", input);
        drawKey(dl, ctx, 5, port.view(), source == 1);
        drawKey(dl, ctx, kPlayerChoice, master[value("pdjl.master", 4)], source == 2);
        drawKey(dl, ctx, 7, mode[value("pdjl.syncMode", 2)], source == 2);
        drawKey(dl, ctx, 8, value("midi.clockLoss", 1) ? "STOP ON LOSS" : "HOLD BPM", false);
        drawKey(dl, ctx, 9, "SYNC SETUP", false);
        dl.text(24, 413, Align::Left, TextStyleId::BodyStrong, p.text2, "MIDI OUTPUT");
        dl.text(1250, 413, Align::Right, TextStyleId::Label, p.text2, "ENABLE STEP OUT IN MIDI SEQ");
        for (int i = 0; i < 5; ++i)
        {
            drawKey(dl, ctx, i + 10, outputNames_[i], value(outputs_[i], 1) == 1);
            drawKey(dl, ctx, i + 15, links_[i], false);
        }
    }
    bool handle(const hal::ControlEvent& e, UiContext&) override
    {
        if (! host_ || ! touch::isTouch(e) || e.value != touch::kDown)
            return false;
        for (int i = 0; i < 20; ++i)
        {
            if (! contains(key(i), touch::x(e), touch::y(e)))
                continue;
            if (i < 5)
                set("midi.syncSource", i);
            else if (i == 5)
                host_->open("utility.sync"); // port list follows the actual MIDI devices
            else if (i == kPlayerChoice)
                cycle("pdjl.master", 5);
            else if (i == 7)
                cycle("pdjl.syncMode", 3);
            else if (i == 8)
                cycle("midi.clockLoss", 2);
            else if (i == 9)
                host_->open("utility.sync");
            else if (i < 15)
                cycle(outputs_[i - 10], 2);
            else
                host_->open(pages_[i - 15]);
            return true;
        }
        return true;
    }
private:
    static constexpr int kPlayerChoice = 6;
    static constexpr std::string_view sources_[] = {"INTERNAL", "MIDI CLOCK", "PRO DJ LINK", "AUDIO IN", "ABLETON LINK"};
    static constexpr std::string_view outputs_[] = {"midi.out.clock", "midi.out.startStop", "midi.out.noteCc",
                                                    "midi.out.songPosition", "midi.clockWhileStopped"};
    static constexpr std::string_view outputNames_[] = {"CLOCK", "TRANSPORT", "NOTE / CC", "POSITION", "CLK AT STOP"};
    static constexpr std::string_view links_[] = {"MIDI PORTS", "CHANNELS", "MIDI SETUP", "DRIFTNET", "LINK CUE"};
    static constexpr std::string_view pages_[] = {"utility.midiPorts", "utility.channelMapOut", "utility.midi",
                                                  "utility.networkAudio", "mixer.cue"};
    static RectF key(int i)
    {
        return {16 + 251 * static_cast<float>(i % 5),
                (i < 10 ? 214.0f : 448.0f) + 94 * static_cast<float>((i / 5) % 2), 242, 78};
    }
    static void drawKey(DrawList& dl, const UiContext& ctx, int i, std::string_view label, bool on)
    {
        Button::draw(dl, ctx, key(i), {label, on ? ButtonStyle::Primary : ButtonStyle::Plain});
    }
    int value(std::string_view id, int max) const
    {
        return std::clamp(static_cast<int>(std::lround(host_->values().get(id, 0))), 0, max);
    }
    void set(std::string_view id, int v) { host_->values().set(id, 0, static_cast<float>(v)); }
    void cycle(std::string_view id, int n) { set(id, (value(id, n - 1) + 1) % n); }
    ScreenHost* host_;
    mutable double painted_ = -1e9;
};

std::unique_ptr<Widget> makeSync(const ScreenSpec&, const BodyArgs& a)
{
    return std::make_unique<SyncPanel>(a.host);
}

std::unique_ptr<Widget> makeConsole(const ScreenSpec&, const BodyArgs& a)
{
    return std::make_unique<Console>(a.host);
}
} // namespace

void registerMixer(ScreenRegistry& screens, BodyRegistry& bodies)
{
    bodies.add("DeckConsole", &makeConsole);
    bodies.add("LinePanel", &makeLine);
    screens.add(ScreenSpec {.id = "mixer.line", .title = "IN 1-2", .parent = "mixer", .body = BodyTemplate::Full,
                            .contextBar = ContextBarKind::Menu, .rail = {}, .bodyComponent = "LinePanel",
                            .strip = {"INPUT", {"", "", "", "", "project.headphoneVolume", "project.masterVolume"}}});
    bodies.add("SyncPanel", &makeSync);
    screens.add(ScreenSpec {.id = "mixer.sync", .title = "SYNC I/O", .parent = "home", .body = BodyTemplate::Full,
                            .contextBar = ContextBarKind::Menu, .rail = {}, .bodyComponent = "SyncPanel",
                            .strip = {"SYNC I/O", {"project.tempo", "", "", "", "project.headphoneVolume",
                                                   "project.masterVolume"}}});
    screens.add(ScreenSpec {.id = "mixer", .title = "MIXER", .parent = "home", .body = BodyTemplate::Full,
                            .contextBar = ContextBarKind::Menu, .rail = {}, .bodyComponent = "DeckConsole",
                            .strip = kPerformanceStrip});
}
} // namespace gui::screens
