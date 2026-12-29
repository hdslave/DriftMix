// One performance surface for the four mixer channels.
#include "gui/core/Feeds.h"
#include "gui/core/Layout.h"
#include "gui/core/Touch.h"
#include "gui/screens/Screens.h"
#include "gui/screens/TrackInfo.h"
#include "gui/screens/effects/ChainScreens.h"
#include "gui/screens/mixer/MixerView.h"
#include "gui/screens/trackmenu/DeckView.h"
#include "gui/screens/xfader/XfaderView.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/DeckTransport.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace gui::screens
{
namespace
{
using Kind = hal::ControlEvent::Kind;
constexpr float kPitch = 314, kWidth = 306, kEnd = layout::contentTop + 402;
constexpr float kHeader = 72, kGap = 3, kControls = 94, kSplit = 224, kLoadX = 218;
constexpr float kBody = layout::contentTop + kHeader;
constexpr float kTop = kBody + 16, kBottom = kEnd - 17;
constexpr RectF card(int t) { return {16 + kPitch * static_cast<float>(t - 1), layout::contentTop, kWidth, 402}; }
constexpr RectF action(int i) { return {16 + static_cast<float>(i) * 125, 566, 121, 66}; }
constexpr RectF stripBounds(float x) { return {x, kBody, kControls - kGap, kEnd - kBody}; }
constexpr RectF waveBounds(float x) { return {x + kControls, kBody, kWidth - kControls, 324 - kGap - kBody}; }
enum Key { Play, Sync, Phones, Filter, Fx, Load };
constexpr RectF button(float x, Key key)
{
    // Draw and hit-test the same edge-to-edge faces, with narrow gutters only between controls.
    constexpr float half = (kWidth - kControls - kGap) / 2;
    switch (key)
    {
    case Play: return {x + kControls, 455, kSplit - kGap - kControls, kEnd - 455};
    case Sync: return {x + kSplit, 455, kWidth - kSplit, kEnd - 455};
    case Phones: return {x + kControls, 324, half, 62};
    case Filter: return {x + kWidth - half, 324, half, 62};
    case Fx: return {x + kControls, 389, kWidth - kControls, 63};
    case Load: return {x + kLoadX, layout::contentTop, kWidth - kLoadX, kHeader};
    }
    return {};
}
static_assert(button(0, Filter).x > button(0, Phones).x + button(0, Phones).w);
static_assert(button(0, Fx).y > button(0, Filter).y + button(0, Filter).h);
static_assert(button(0, Play).y > button(0, Fx).y + button(0, Fx).h);
static_assert(button(0, Sync).x > button(0, Play).x + button(0, Play).w);
constexpr int kInputKey = 3;
constexpr std::string_view kActions[] = {"SOURCE", "MIDI SEQ", "FX", "IN 1-2", "MASTER", "MASTER XY",
                                         "4 WAVES", "2 WAVES", "INTERNAL", "SYNC I/O"};
constexpr float marker(float volume) { return kBottom - (kBottom - kTop) * volume / 127.0f; }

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

void timeline(DrawList& dl, const UiContext& ctx, const DeckView& song, float x, std::uint32_t ink)
{
    const auto& p = ctx.palette;
    const auto wave = waveBounds(x);
    // Overlap the rounded backgrounds behind the meters, keeping the touch targets separate.
    constexpr float radius = 4, join = kGap + 2 * radius;
    dl.fill({wave.x - join, wave.y, wave.w + join, wave.h}, p.bg, radius);
    if (! song.ready())
    {
        const auto text = song.plugin ? "INSTRUMENT" : song.sample ? "SAMPLE" : song.line ? "LIVE INPUT" : song.state == DeckView::State::Failed ? "READ ERROR" :
                          song.state == DeckView::State::Loading ? "LOADING" : "EMPTY";
        dl.text(wave.x + wave.w / 2, CapMid {271}, Align::Centre, TextStyleId::Label, p.text2, text);
        return;
    }
    constexpr int columns = static_cast<int>(waveBounds(0).w - 8) / 2;
    constexpr float span = 2 * columns;
    const float start = wave.x + 4;
    const float head = start + span * song.fraction();
    if (const auto* peaks = song.wave.whole)
        for (int i = 0; i < columns; ++i)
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
            const float h = 2 + std::min(38.0f, static_cast<float>(peak + 3 * sum / (end - first)) * 0.049f);
            const float at = start + 2 * static_cast<float>(i);
            dl.fill({at, 271 - h, 2, h}, at < head ? p.text3 : ink);
        }
    if (song.length > 0)
    {
        const auto at = [&](double t) { return start + span * static_cast<float>(t / song.length); };
        for (const auto cue : song.hotCues)
            if (cue >= 0 && cue < song.length)
                dl.fill({at(cue), 225, 4, 7}, p.warn);
        if (song.loop.active)
            dl.fill({at(song.loop.in), 267, std::max(3.0f, at(song.loop.out) - at(song.loop.in)), 5}, p.warn);
        if (song.loop.returning >= 0)
            dl.fill({at(song.loop.returning), 225, 3, 47}, p.accent);
        if (song.loop.active || song.loop.pending() || song.loop.slip)
        {
            FixedText<24> label;
            if (song.loop.active && song.beat > 0)
                label.format("%s %.3g", song.loop.slip ? "SLIP" : "LOOP", (song.loop.out - song.loop.in) / song.beat);
            else
                label.set(song.loop.pending() ? "SET OUT" : song.loop.slip ? "SLIP" : "LOOP");
            const float left = song.fraction() < 0.5f ? start + span - 93 : start;
            dl.fill({left, 225, 93, 22}, p.bg, 3);
            dl.text(left + 46, CapMid {236}, Align::Centre, TextStyleId::Caption, p.warn, label.view());
        }
    }
    dl.fill({head - 3, 225, 6, 47}, p.bg);
    dl.fill({head - 1, 225, 3, 47}, p.text1);
    const int beat = song.beatOfBar(song.seconds);
    constexpr float beatStep = (span + 4) / 4;
    for (int i = 0; i < 4; ++i)
        dl.fill({start + beatStep * static_cast<float>(i), 277, beatStep - 4, 8}, beat == i ? ink : p.surface3, 2);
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
    dl.text(start, CapMid {303}, Align::Left, TextStyleId::BodyStrong, left <= 30 ? p.warn : p.text1,
            time.view(), 0, {start, start + timeWidth});
    dl.text(start + span, CapMid {303}, Align::Right, status,
            ! song.error.empty() || song.waiting ? p.warn : song.sync ? p.accent : p.text1, bpm.view(), 0,
            {start + timeWidth + 4, start + span});
}

class Console final : public Widget
{
public:
    explicit Console(ScreenHost* host) : host_(host) {}
    RectF bounds() const noexcept override { return layout::bodyRects(BodyTemplate::Full).content; }
    bool dirty(double now) const override { return now < painted_ || now - painted_ >= 40; }

    void build(DrawList& dl, const UiContext& ctx) const override
    {
        painted_ = ctx.nowMs;
        if (! host_)
            return;
        const auto* decks = host_->viewAs<DeckOverview>(kDeckOverview);
        const DeckView empty;
        const auto& p = ctx.palette;
        const bool external = trackFlag(*host_, "routing.assign", 1);
        const auto phones = cue();
        const auto* mixer = host_->viewAs<MixerView>("mixer");
        const int line = mixer ? mixer->line.route : 0;
        const auto* xf = host_->viewAs<XfaderView>(kXfaderView);
        for (int t = 1; t <= base::kDecks; ++t)
        {
            const auto& d = decks ? (*decks)[static_cast<std::size_t>(t - 1)] : empty;
            const auto r = card(t);
            const float x = r.x;
            const auto ink = theme::trackColour(p, padColour(*host_, t), false);
            const bool selected = host_->state().selectedTrack == t;
            dl.fill(r, p.surface1, 4);
            const auto load = button(x, Load);
            const bool art = d.song && d.song->cover.pixels;
            if (art)
                dl.image({x, r.y, kHeader, kHeader}, d.song->cover, p.surface1);
            const float left = x + (art ? kHeader + 5 : 8);
            const float right = load.x - 5;
            dl.fill({left, 161, 6, 18}, ink, 2);
            FixedText<24> label;
            label.format("%s %d", d.line ? "IN" : d.plugin ? "PLUG" : d.sample ? "SMPL" : "DECK", t);
            dl.text(left + 12, CapMid {170}, Align::Left, TextStyleId::Caption, p.text1, label.view());
            const auto bit = 1u << (t - 1);
            const bool pfl = (phones.pads & bit) != 0;
            const bool muted = trackFlag(*host_, "track.mute", t);
            const bool assigned = mixer && (mixer->filterDecks & bit);
            if (muted)
                label.set("MUTED");
            else if (external)
                label.format("OUT %d-%d", t * 2 - 1, t * 2);
            else if (xf && xf->enabled)
                label.set((xf->groupB & bit) != 0 ? "SIDE B" : "SIDE A");
            else
                label.set("THRU");
            dl.text(right, CapMid {170}, Align::Right, TextStyleId::Caption, muted ? p.rec : p.text2, label.view());
            const auto emptyName = d.plugin ? "Select plugin" : d.sample ? "No sample" : "No song";
            const auto title = d.song && ! d.song->info.title.empty() ? std::string_view(d.song->info.title)
                                                                      : d.name.empty() ? emptyName : d.name;
            const float room = right - left;
            const bool longName = ctx.measure && ctx.measure(TextStyleId::Title, title) > room;
            const auto style = longName ? TextStyleId::ValueS : TextStyleId::Title;
            // When scrolling is off, shorten the middle of the name so the identifying suffix stays visible.
            if (selected || ! ctx.scrollNames)
                TrackTile::drawName(dl, ctx, left, 202, room, style, p.text1, title);
            else
                dl.text(left, 202, Align::Left, style, p.text1, title, 0, {left, right});
            Button::draw(dl, ctx, load, {d.line ? "IN 1-2" : d.plugin ? "PICK" : "LOAD", ButtonStyle::Plain});
            timeline(dl, ctx, d, x, ink);
            strip(dl, ctx, t, x, selected, ink);
            const auto key = [&](Key which, std::string_view text, bool on, std::uint32_t colour) {
                const auto b = button(x, which);
                draw::controlFace(dl, p, b, on ? colour : p.surface2, tokens::radiusS);
                dl.text(b.x + b.w / 2, CapMid {b.y + b.h / 2}, Align::Centre, TextStyleId::Label,
                        on ? p.bg : p.text1, text);
            };
            key(Phones, "HP CUE", pfl, p.warn);
            key(Filter, "FILTER", assigned && mixer->filterActive, p.accent);
            if (assigned && ! mixer->filterActive)
                dl.stroke(button(x, Filter), p.accent, 3, tokens::radiusS);
            key(Fx, "FX", false, p.accent);
            if (d.plugin || d.sample)
            {
                Button::draw(dl, ctx, button(x, Play), {"EDIT", ButtonStyle::Primary});
                Button::draw(dl, ctx, button(x, Sync), {"SEQ", ButtonStyle::Plain});
            }
            else
            {
                if (d.line)
                    Button::draw(dl, ctx, button(x, Play), {"LIVE", ButtonStyle::Primary});
                else if (d.state == DeckView::State::Empty || d.state == DeckView::State::Failed)
                    Button::draw(dl, ctx, button(x, Play), {"BROWSE", selected ? ButtonStyle::Primary : ButtonStyle::Plain});
                else
                    deckTransport(dl, ctx, button(x, Play), d.ready(), d.playing && ! d.cueing);
                const bool takeTempo = host_->state().shift;
                Button::draw(dl, ctx, button(x, Sync), {takeTempo ? "BPM" : "SYNC",
                    d.sync ? ButtonStyle::Primary : ButtonStyle::Plain, d.line || ! d.ready() ||
                    (takeTempo && (d.bpm() <= 0 || ! host_->state().syncBadge.empty()))});
            }
            if (selected)
                dl.stroke(r, ink, 3, 4);
        }
        for (int i = 0; i < static_cast<int>(std::size(kActions)); ++i)
        {
            const bool input = i == kInputKey;
            const bool fifth = input && line == base::LineInput::kThru;
            const auto text = fifth ? "5 THRU" : i == 8 && external ? "EXTERNAL" : kActions[i];
            const bool lit = (i == 8 && external) || (input && line != 0);
            Button::draw(dl, ctx, action(i), {text, lit ? ButtonStyle::Primary : ButtonStyle::Plain});
            if (fifth)
                meter(dl, ctx, host_->feeds().track(line), {action(i).x + 7, 613, action(i).w - 14, 18});
            if (i == 4)
                meter(dl, ctx, host_->feeds().master(), {action(i).x + 7, 613, action(i).w - 14, 18});
        }
    }

    bool handle(const hal::ControlEvent& e, UiContext&) override
    {
        if (! host_)
            return false;
        const int selected = host_->state().selectedTrack;
        if (e.control == hal::Control::Selector && e.kind == Kind::Turn)
        {
            host_->selectTrack(((selected - 1 + e.value) % base::kDecks + base::kDecks) % base::kDecks + 1);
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
        for (int i = 0; i < static_cast<int>(std::size(kActions)); ++i)
            if (contains(action(i), x, y))
                return activate(i);
        for (int t = 1; t <= base::kDecks; ++t)
        {
            const auto r = card(t);
            if (! contains(r, x, y))
                continue;
            host_->selectTrack(t);
            const auto* mixer = host_->viewAs<MixerView>("mixer");
            const bool line = mixer && mixer->line.route == t;
            const auto hit = [&](Key k) { return contains(button(r.x, k), x, y); };
            const auto* source = host_->viewAs<DeckView>(kDeckView);
            const bool instrument = source && (source->plugin || source->sample);
            const bool waveform = contains(waveBounds(r.x), x, y);
            const bool header = y < r.y + kHeader && ! hit(Load);
            if (instrument && (hit(Play) || waveform || header))
                return host_->open("track.menu");
            if (instrument && hit(Sync))
                return host_->open("track.sequence");
            if (hit(Play))
            {
                if (line)
                    return host_->open("mixer.line");
                const auto* song = host_->viewAs<DeckView>(kDeckView);
                if (song && (song->state == DeckView::State::Empty || song->state == DeckView::State::Failed))
                    return host_->open("track.browse");
                if (song && song->ready())
                    host_->command({kDeckPlay});
            }
            else if (hit(Phones))
            {
                const auto hp = cue();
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
            else if (hit(Sync) && ! line)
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
    base::CueSelection cue() const
    {
        const auto* view = host_->viewAs<MixerView>("mixer");
        return view ? view->cue : base::CueSelection{};
    }
    void toggle(std::string_view key, int t)
    {
        setTrackParam(*host_, key, t, trackFlag(*host_, key, t) ? 0.0f : 1.0f);
    }
    bool activate(int i)
    {
        switch (i)
        {
        case 0: return host_->open("track.type");
        case 1: return host_->open("track.sequence");
        case 2: return openBusChain(*host_, base::FxScope::Send);
        case kInputKey: return host_->open("mixer.line");
        case 4: return openBusChain(*host_, base::FxScope::Master);
        case 5: return host_->open("xyfx");
        case 6: return host_->open("waves.four");
        case 7: return host_->open("waves.two");
        case 8:
        {
            const auto* m = host_->viewAs<MixerView>("mixer");
            if (m && std::popcount(m->filterDecks) > 1 && ! trackFlag(*host_, "routing.assign", 1))
            {
                host_->showToast("Select one FILTER deck before switching to EXTERNAL");
                return true;
            }
            if (m && m->line.route == base::LineInput::kThru && ! trackFlag(*host_, "routing.assign", 1))
            {
                host_->showToast("Turn off Track 5 before using all four output pairs");
                return host_->open("mixer.line");
            }
            toggle("routing.assign", 1);
            return true;
        }
        case 9: return host_->open("mixer.sync");
        default: return false;
        }
    }
    void strip(DrawList& dl, const UiContext& ctx, int t, float x, bool selected, std::uint32_t ink) const
    {
        const auto& p = ctx.palette;
        const float volume = trackParam(*host_, "track.volume", t);
        const float cap = marker(volume);
        dl.fill(stripBounds(x), p.bg, 4);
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
            const float bottom = kBottom + 6;
            constexpr float height = kBottom - kTop + 12;
            const auto lit = std::clamp((db + 54.0f) / 60.0f, 0.0f, 1.0f) * height;
            dl.fill({left, bottom - height, 7, height}, p.surface2, 2);
            if (lit > 0)
                dl.fill({left, bottom - lit, 7, lit}, db >= 0 ? p.warn : ink, 2);
        }
        const auto face = selected ? ink : p.text2;
        dl.fill({x + 6, cap - 15, 60, 30}, face, 4);
        FixedText<12> value;
        value.format("%d", static_cast<int>(volume));
        dl.text(x + 36, CapMid {cap}, Align::Centre, TextStyleId::Label, p.bg, value.view());
    }
    ScreenHost* host_;
    mutable double painted_ = -1e9;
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
            Button::draw(dl, ctx, destination(i), {routes[i], style(line.route == i), i == base::LineInput::kThru && external});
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
            if (contains(destination(i), x, y))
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
