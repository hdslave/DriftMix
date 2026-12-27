// DriftMix's two performance views share the same deck order and transport targets.
#include "gui/core/Feeds.h"
#include "gui/core/Layout.h"
#include "gui/core/Touch.h"
#include "gui/screens/Screens.h"
#include "gui/screens/TrackInfo.h"
#include "gui/screens/effects/ChainScreens.h"
#include "gui/screens/mixer/FaderTouch.h"
#include "gui/screens/mixer/MixerView.h"
#include "gui/screens/trackmenu/DeckView.h"
#include "gui/screens/xfader/XfaderView.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/DeckTransport.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>
#include <cmath>

namespace gui::screens
{
namespace
{
using Kind = hal::ControlEvent::Kind;
constexpr float kPitch = 314, kWidth = 306, kTop = 241, kBottom = 378;
constexpr RectF card(int t) { return {16 + kPitch * static_cast<float>(t - 1), layout::contentTop, kWidth, 402}; }
constexpr RectF action(int i) { return {16 + static_cast<float>(i) * 139, 566, 135, 66}; }
constexpr RectF button(float x, int i)
{
    if (i == 0)
        return {x + 9, 398, 166, 82};
    if (i == 1)
        return {x + 181, 398, 116, 82};
    return {x + 9 + 147 * static_cast<float>(i - 2), 486, 141, 60};
}
static_assert(button(0, 0).x + button(0, 0).w < button(0, 1).x);
static_assert(button(0, 0).y + button(0, 0).h < button(0, 2).y);
constexpr int kInputKey = 6;
constexpr std::string_view kActions[] = {"MIXER", "MIDI SEQ", "SEND A", "SEND B", "MASTER", "HP CUE", "IN 1-2", "INTERNAL", "SYNC I/O"};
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
    dl.fill({x + 12, 232, 282, 104}, p.bg, 6);
    if (! song.ready())
    {
        const auto text = song.line ? "LIVE INPUT" : song.state == DeckView::State::Failed ? "READ ERROR" :
                          song.state == DeckView::State::Loading ? "LOADING" : "LOAD SONG";
        dl.text(x + 153, 284, Align::Centre, TextStyleId::ValueS, p.text2, text);
        return;
    }
    // The overview is already averaged in the decoder. Combine all three bands for
    // each column so a loud kick does not hide the quieter breaks in a whole song.
    constexpr int columns = 135;
    const float head = x + 18 + 270 * song.fraction();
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
            const float h = 2 + std::min(68.0f, static_cast<float>(peak + 3 * sum / (end - first)) * 0.08f);
            const float at = x + 18 + 2 * static_cast<float>(i);
            dl.fill({at, 309 - h, 2, h}, at < head ? p.text3 : ink);
        }
    if (song.length > 0)
        for (const auto cue : song.hotCues)
            if (cue >= 0 && cue < song.length)
                dl.fill({x + 16 + 270 * static_cast<float>(cue / song.length), 236, 5, 8}, p.warn);
    if (song.length > 0 && (song.loop.active || song.loop.pending() || song.loop.slip))
    {
        const auto at = [&](double t) { return x + 18 + 270 * static_cast<float>(t / song.length); };
        if (song.loop.active)
            dl.fill({at(song.loop.in), 303, std::max(4.0f, at(song.loop.out) - at(song.loop.in)), 6}, p.warn);
        if (song.loop.returning >= 0)
            dl.fill({at(song.loop.returning), 236, 3, 75}, p.accent);
        FixedText<24> label;
        if (song.loop.active && song.beat > 0)
            label.format("%s %.3g", song.loop.slip ? "SLIP" : "LOOP", (song.loop.out - song.loop.in) / song.beat);
        else
            label.set(song.loop.pending() ? "SET OUT" : song.loop.active ? (song.loop.slip ? "SLIP LOOP" : "LOOP") : "SLIP");
        const float left = song.fraction() < 0.5f ? x + 164 : x + 20;
        dl.fill({left, 237, 124, 26}, p.bg, 4);
        dl.text(left + 62, 250, Align::Centre, TextStyleId::Caption, p.warn, label.view());
    }
    dl.fill({head - 3, 236, 7, 75}, p.bg);
    dl.fill({head - 1, 236, 3, 75}, p.text1);
    const int beat = song.beatOfBar(song.seconds);
    for (int i = 0; i < 4; ++i)
    {
        const bool active = beat == i;
        dl.fill({x + 18 + 69 * static_cast<float>(i), 318, 63, 10}, active ? ink : p.surface3, 2);
    }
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
    dl.text(x + 14, 355, Align::Left, TextStyleId::ValueS, left <= 30 ? p.warn : p.text1, time.view());
    dl.text(x + 292, 355, Align::Right, TextStyleId::Label,
            ! song.error.empty() || song.waiting ? p.warn : song.sync ? p.accent : p.text1, bpm.view());
}

class Console final : public Widget
{
public:
    Console(ScreenHost* host, bool mixer) : host_(host), mixer_(mixer) {}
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
            dl.fill(r, p.surface1, 8);
            if (selected)
                dl.stroke(r, ink, 3, 8);
            dl.fill({x + 12, 164, 8, 30}, ink, 3);
            FixedText<24> label;
            label.format("DECK %d", t);
            dl.text(x + 28, 180, Align::Left, TextStyleId::ValueS, p.text1, label.view());
            const bool pfl = (phones.pads & (1u << (t - 1))) != 0;
            const bool muted = trackFlag(*host_, "track.mute", t);
            if (muted)
                label.set("MUTED");
            else if (external)
                label.format("OUT %d-%d", t * 2 - 1, t * 2);
            else if (xf && xf->enabled)
                label.set((xf->groupB & (1u << (t - 1))) != 0 ? "SIDE B" : "SIDE A");
            else
                label.set("THRU");
            dl.text(x + 292, 180, Align::Right, TextStyleId::Label, muted ? p.warn : p.text2, label.view());
            char buf[128];
            const auto name = TrackTile::middleTruncate(d.name.empty() ? "No song" : d.name, 280,
                                                        TextStyleId::Label, ctx.measure, buf, sizeof buf);
            dl.text(x + 14, 213, Align::Left, TextStyleId::Label, p.text1, name);
            if (mixer_)
                strip(dl, ctx, t, x, selected);
            else
                timeline(dl, ctx, d, x, ink);
            if (! mixer_)
                meter(dl, ctx, host_->feeds().track(t), {x + 14, 373, 278, 20});
            if (d.line)
                Button::draw(dl, ctx, button(x, 0), {"IN 1-2", ButtonStyle::Primary});
            else
                deckTransport(dl, ctx, button(x, 0), d.ready(), d.playing && ! d.cueing);
            const bool takeTempo = ! mixer_ && host_->state().shift;
            Button::draw(dl, ctx, button(x, 1), {mixer_ || d.line ? "MUTE" : takeTempo ? "SET BPM" : "SYNC",
                (mixer_ || d.line ? muted : d.sync) ? ButtonStyle::Primary : ButtonStyle::Plain, ! mixer_ && ! d.line && (! d.ready() ||
                    (takeTempo && (d.bpm() <= 0 || ! host_->state().syncBadge.empty())))});
            const auto hp = button(x, 2);
            draw::controlFace(dl, p, hp, pfl ? p.warn : p.surface2, tokens::radiusS);
            dl.text(hp.x + hp.w / 2, CapMid{hp.y + hp.h / 2}, Align::Centre, TextStyleId::Label,
                    pfl ? p.bg : p.text1, "HP CUE");
            Button::draw(dl, ctx, button(x, 3), {mixer_ || d.line ? "FX CHAIN" : "LOAD"});
        }
        for (int i = 0; i < static_cast<int>(std::size(kActions)); ++i)
        {
            const bool input = i == kInputKey && mixer_;
            const bool fifth = input && line == base::LineInput::kThru;
            const auto text = i == 0 && mixer_ ? "DECKS" : i == 5 && ! mixer_ ? "4 WAVES" :
                              i == kInputKey && ! mixer_ ? "2 WAVES" : fifth ? "5 THRU" :
                              i == 7 && external ? "EXTERNAL" : kActions[i];
            const bool lit = (i == 7 && external) || (input && line != 0) || (i == 5 && mixer_ && phones.active());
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
            if (e.value == touch::kUp || selected != fader_.track())
                fader_.end();
            else if (const auto at = fader_.drag(y, kTop, kBottom))
                setTrackParam(*host_, "track.volume", selected, std::round(127 * (kBottom - *at) / (kBottom - kTop)));
            return true;
        }
        fader_.end();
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
            if (contains(button(r.x, 0), x, y))
            {
                if (line)
                    return host_->open("mixer.line");
                host_->command({kDeckPlay});
            }
            else if (contains(button(r.x, 1), x, y))
            {
                if (mixer_ || line)
                    toggle("track.mute", t);
                else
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
            }
            else if (contains(button(r.x, 2), x, y))
            {
                const auto hp = cue();
                host_->command({"mixer.setCue", hp.pads ^ (1 << (t - 1)), static_cast<int>(hp.input)});
            }
            else if (contains(button(r.x, 3), x, y))
            {
                if (mixer_ || line)
                    openBusChain(*host_, base::FxScope::Track);
                else
                    host_->open("track.browse");
            }
            else if (mixer_ && y >= kTop - 12 && y <= kBottom + 12)
            {
                if (selected == t && x < r.x + 110)
                    fader_.begin(t, y, marker(trackParam(*host_, "track.volume", t)));
            }
            else if (y < 395 && (selected == t || (! mixer_ && y >= 230)))
            {
                const auto* song = host_->viewAs<DeckView>(kDeckView);
                if (line)
                    return host_->open("mixer.line");
                if (song && song->ready() && ! mixer_ && y >= 230)
                    host_->open(kDeckScreen);
                else
                    host_->open(song && song->state == DeckView::State::Empty ? "track.browse" : "track.menu");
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
        case 0: return host_->open(mixer_ ? "home" : "mixer");
        case 1: return host_->open("track.sequence");
        case 2: return openBusChain(*host_, base::FxScope::Send);
        case 3: return openBusChain(*host_, base::FxScope::SendB);
        case 4: return openBusChain(*host_, base::FxScope::Master);
        case 5: return host_->open(mixer_ ? "mixer.cue" : "waves.four");
        case kInputKey: return host_->open(mixer_ ? "mixer.line" : "waves.two");
        case 7:
        {
            const auto* m = host_->viewAs<MixerView>("mixer");
            if (m && m->line.route == base::LineInput::kThru && ! trackFlag(*host_, "routing.assign", 1))
            {
                host_->showToast("Turn off Track 5 before using all four output pairs");
                return host_->open("mixer.line");
            }
            toggle("routing.assign", 1);
            return true;
        }
        case 8: return host_->open("mixer.sync");
        default: return false;
        }
    }
    void strip(DrawList& dl, const UiContext& ctx, int t, float x, bool selected) const
    {
        const auto& p = ctx.palette;
        const float volume = trackParam(*host_, "track.volume", t);
        dl.fill({x + 48, kTop, 10, kBottom - kTop}, p.bg, 4);
        for (int tick = 0; tick <= 4; ++tick)
        {
            const float at = kTop + (kBottom - kTop) * static_cast<float>(tick) / 4;
            dl.fill({x + 26, at, 14, 2}, p.borderStrong);
            dl.fill({x + 66, at, 14, 2}, p.borderStrong);
        }
        dl.fill({x + 14, marker(volume) - 11, 78, 22}, selected ? p.accent : p.text2, 4);
        dl.fill({x + 20, marker(volume) - 1, 66, 2}, p.bg);
        meter(dl, ctx, host_->feeds().track(t), {x + 112, 236, 174, 20});
        constexpr std::string_view keys[] = {"track.volume", "send.amount", "track.sendB"};
        constexpr std::string_view names[] = {"LEVEL", "SEND A", "SEND B"};
        for (int i = 0; i < 3; ++i)
        {
            FixedText<12> number;
            const auto amount = trackParam(*host_, keys[i], t);
            number.format("%d", static_cast<int>(amount));
            const float y = 282 + 42 * static_cast<float>(i);
            dl.text(x + 112, y, Align::Left, TextStyleId::Label, p.text2, names[i]);
            dl.text(x + 286, y, Align::Right, TextStyleId::ValueS, p.text1, number.view());
            dl.fill({x + 112, y + 16, 174, 4}, p.surface3, 2);
            if (amount > 0)
                dl.fill({x + 112, y + 16, 174 * amount / 127, 4}, i == 1 ? p.accent : i == 2 ? p.warn : p.text2, 2);
        }
    }
    ScreenHost* host_;
    bool mixer_;
    mutable double painted_ = -1e9;
    FaderTouch fader_;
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
        Button::draw(dl, ctx, lower(0), {"DECKS"});
        Button::draw(dl, ctx, lower(1), {"MIXER"});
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
            return host_->open("mixer");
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
        dl.text(440, 180, Align::Left, TextStyleId::ValueS, p.text1, state.bpm.view());
        dl.text(640, 180, Align::Centre, TextStyleId::Label, p.text2, state.position.view());
        dl.text(1250, 180, Align::Right, TextStyleId::Label, state.syncLost ? p.warn : p.accent,
                state.syncLost ? "CLOCK LOST" : names[source]);
        for (int i = 0; i < 5; ++i)
            drawKey(dl, ctx, i, names[i], source == i);
        constexpr std::string_view master[] = {"AUTO", "PLAYER 1", "PLAYER 2", "PLAYER 3", "PLAYER 4"};
        constexpr std::string_view mode[] = {"BPM", "BEAT", "BAR"};
        FixedText<32> port;
        port.format("MIDI PORT %d", std::max(1, value("midi.syncPort", 8)));
        drawKey(dl, ctx, 5, port.view(), source == 1);
        drawKey(dl, ctx, kPlayerChoice, master[value("pdjl.master", 4)], source == 2);
        drawKey(dl, ctx, 7, mode[value("pdjl.syncMode", 2)], source == 2);
        drawKey(dl, ctx, 8, value("midi.clockLoss", 1) ? "STOP ON LOSS" : "HOLD BPM", false);
        drawKey(dl, ctx, 9, "SYNC SETUP", false);
        dl.text(24, 413, Align::Left, TextStyleId::BodyStrong, p.text2, "MIDI OUTPUT");
        dl.text(1250, 413, Align::Right, TextStyleId::Label, p.text2, "ENABLE STEP OUT PER MIDI SEQUENCER");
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
    static constexpr std::string_view outputNames_[] = {"CLOCK", "TRANSPORT", "NOTE / CC", "POSITION", "STOPPED CLK"};
    static constexpr std::string_view links_[] = {"MIDI PORTS", "CHANNELS", "MIDI SETUP", "DRIFTNET", "DECKS"};
    static constexpr std::string_view pages_[] = {"utility.midiPorts", "utility.channelMapOut", "utility.midi",
                                                  "utility.networkAudio", "home"};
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

std::unique_ptr<Widget> makeConsole(const ScreenSpec& s, const BodyArgs& a)
{
    return std::make_unique<Console>(a.host, s.id == "mixer");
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
                            .strip = {"DECK {track}",
                                {"track.volume", "track.pan", "send.amount", "track.sendB", "project.headphoneVolume",
                                 "project.masterVolume"}, 1u << 4,
                                {"send.postFader", "project.sendIntoMaster", "project.sendVolume", "project.sendBVolume",
                                 "project.headphoneVolume", "project.masterVolume"}, "RETURNS"}});
}
} // namespace gui::screens
