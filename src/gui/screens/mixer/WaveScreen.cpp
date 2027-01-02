// A common beat scale for two or four independent players. Changing the visible pair never changes routing.
#include "gui/core/Layout.h"
#include "gui/core/PerformanceLayout.h"
#include "gui/core/Touch.h"
#include "gui/screens/Screens.h"
#include "gui/screens/TrackInfo.h"
#include "gui/screens/effects/ChainScreens.h"
#include "gui/screens/mixer/MixerView.h"
#include "gui/screens/mixer/MutedDeck.h"
#include "gui/screens/trackmenu/DeckWave.h"
#include "gui/screens/xfader/XfaderView.h"
#include "gui/theme/HeadphoneCue.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/DeckTransport.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace gui::screens
{
namespace
{
using Kind = hal::ControlEvent::Kind;
constexpr int kPairs[][2] = {{1, 2}, {1, 3}, {1, 4}, {2, 3}, {2, 4}, {3, 4}};
constexpr int kSpans[] = {4, 8, 16};
constexpr int kColumns = 400; // physical pixels, 25, 50 or 100 per beat
constexpr float kLeft = 278.4f;
constexpr RectF row(int i, bool two)
{
    const float pitch = two ? 204 : 102;
    return {16, layout::contentTop + pitch * static_cast<float>(i), 1248, pitch - 6};
}
constexpr RectF key(RectF r, int i)
{
    constexpr float x[] = {928, 1048, 1152}, width[] = {114, 98, 104};
    if (i == 4)
        return {x[1], r.y + 108, x[2] + width[2] - x[1], r.h - 110};
    const float h = i < 3 ? (r.h - 16) : r.h - 110;
    if (i < 3 && r.h > 100)
        return {x[i], r.y + 8, width[i], 94};
    return {x[i % 3], r.y + (i < 3 ? 8 : 108), width[i % 3], h};
}

class Waves final : public Widget
{
public:
    Waves(ScreenHost* host, bool two) : host_(host), two_(two)
    {
        if (! host)
            return;
        host->state().twoWaves = two;
        if (two)
            focusPair();
    }
    RectF bounds() const noexcept override
    {
        auto area = layout::bodyRects(BodyTemplate::Full).content;
        area.h = layout::performance::actionBottom - area.y;
        return area;
    }
    bool dirty(double now) const override { return moving_ || now < painted_ || now - painted_ >= 32; }

    void build(DrawList& dl, const UiContext& ctx) const override
    {
        painted_ = ctx.nowMs;
        moving_ = false;
        if (! host_)
            return;
        const auto* decks = host_->viewAs<DeckOverview>(kDeckOverview);
        const auto* xf = host_->viewAs<XfaderView>(kXfaderView);
        const auto hp = cue();
        const auto& ui = host_->state();
        const auto quiet = mutedDeckPalette(ctx.palette);
        UiContext mutedControls {quiet, ctx.measure, ctx.nowMs, ctx.focus};
        mutedControls.refreshMs = ctx.refreshMs; // keep the moving grid on the same time base during mute
        const DeckView empty;
        for (int i = 0; i < count(); ++i)
        {
            const int t = track(i);
            const auto& d = decks ? (*decks)[static_cast<std::size_t>(t - 1)] : empty;
            const auto r = row(i, two_);
            const bool muted = ui.tracks[static_cast<std::size_t>(t - 1)].muted;
            const auto& controls = muted ? mutedControls : ctx;
            const auto& p = controls.palette;
            const auto ink = muted ? p.text1 : theme::trackColour(p, padColour(*host_, t), false);
            dl.fill(r, p.surface1, 8);
            if (ui.selectedTrack == t)
                dl.stroke(r, muted ? ctx.palette.text1 : ink, 3, 8);
            legend(dl, controls, r, t, d, ink, muted, xf);
            if (d.ready())
            {
                auto& wave = waves_[static_cast<std::size_t>(i)];
                if (! wave)
                    wave = std::make_unique<DeckWave>(host_, kLeft, r.y + (two_ ? 4 : 8), kColumns,
                                                      two_ ? 86 : 50, two_);
                wave->draw(dl, controls, d, ink, ui.waveBeats);
                moving_ |= d.playing && ! d.held && ! d.waiting;
            }
            else
            {
                const RectF field {kLeft, r.y + 8, kColumns * DeckWave::kPixel, r.h - 16};
                draw::controlFace(dl, p, field, p.surface2, tokens::radiusS);
                const auto label = d.sample ? "EDIT SAMPLE" : d.plugin ? "EDIT PLUGIN" : d.line ? "LIVE INPUT   /   IN 1-2" : d.state == DeckView::State::Loading ? "LOADING" :
                                   d.state == DeckView::State::Failed ? "LOAD FAILED   /   RETRY" : "TAP TO LOAD";
                dl.text(field.x + field.w / 2, CapMid {field.y + field.h / 2}, Align::Centre,
                        TextStyleId::Label, p.text1, label);
            }
            if (d.sample || d.plugin)
                Button::draw(dl, controls, key(r, 0), {"EDIT"});
            else if (d.line)
                Button::draw(dl, controls, key(r, 0), {"IN 1-2", ButtonStyle::Primary});
            else
                deckTransport(dl, controls, key(r, 0), d.ready(), d.playing && ! d.cueing);
            Button::draw(dl, controls, key(r, 1), {"SYNC", active(d.sync), ! d.ready() && ! d.plugin});
            const bool pfl = (hp.pads & (1u << (t - 1))) != 0;
            const auto phones = key(r, 2);
            const auto cueKey = theme::activeCueKey(p, muted, p.bg);
            draw::controlFace(dl, p, phones, pfl ? cueKey.face : p.surface2, tokens::radiusS);
            dl.text(phones.x + phones.w / 2, CapMid {phones.y + phones.h / 2}, Align::Centre, TextStyleId::Label,
                    pfl ? cueKey.label : p.text1, "HP CUE");
            if (two_)
            {
                Button::draw(dl, controls, key(r, 3), {d.line ? "INPUT" : d.plugin ? "PICK" : "LOAD"});
                Button::draw(dl, controls, key(r, 4), {d.loop.active ? "EXIT" : "LOOP 4", active(d.loop.active),
                                                        ! d.ready() || (! d.loop.active && d.beat <= 0)});
            }
        }
        Button::draw(dl, ctx, action(0), {"HOME"});
        Button::draw(dl, ctx, action(1), {"MASTER"});
        Button::draw(dl, ctx, action(2), {two_ ? "4 WAVES" : "2 WAVES"});
        FixedText<24> pair;
        pair.format("PAIR %d+%d", track(0), track(1));
        Button::draw(dl, ctx, action(3), {two_ ? pair.view() : "PLAYER"});
        for (int i = 0; i < 3; ++i)
        {
            FixedText<24> label;
            label.format("%d BEATS", kSpans[i]);
            Button::draw(dl, ctx, action(4 + i), {label.view(), active(ui.waveBeats == kSpans[i])});
        }
    }

    bool handle(const hal::ControlEvent& e, UiContext&) override
    {
        if (! host_)
            return false;
        const int selected = host_->state().selectedTrack;
        if (e.control == hal::Control::Selector && e.kind == Kind::Turn)
        {
            int i = 0;
            while (i < count() && track(i) != selected)
                ++i;
            host_->selectTrack(track(((i + e.value) % count() + count()) % count()));
            return true;
        }
        if (e.control == hal::Control::SelectorPush && e.kind == Kind::Press)
            return player();
        if (! touch::isTouch(e))
            return false;
        if (e.value != touch::kDown)
            return true;
        const float x = touch::x(e), y = touch::y(e);
        for (int i = 0; i < 7; ++i)
            if (contains(action(i), x, y))
                return activate(i);
        for (int i = 0; i < count(); ++i)
        {
            const auto r = row(i, two_);
            if (! contains(r, x, y))
                continue;
            const int t = track(i);
            host_->selectTrack(t);
            if (host_->state().selectedTrack != t)
                return true;
            for (int k = 0; k < (two_ ? 5 : 3); ++k)
                if (contains(key(r, k), x, y))
                    return press(k, t);
            if (x >= kLeft && x < kLeft + kColumns * DeckWave::kPixel)
                return player();
            return true;
        }
        return false;
    }

private:
    RectF action(int i) const
    {
        const bool compact = i == 0 || (host_->midiMap && host_->midiMap->active());
        const float bottom = compact ? layout::contentBottom : layout::performance::actionBottom;
        constexpr float width = layout::performance::waveActionWidth;
        return {16 + static_cast<float>(i) * (width + 5), 566, width, bottom - 566};
    }

    static ButtonStyle active(bool on) { return on ? ButtonStyle::Primary : ButtonStyle::Plain; }
    int count() const { return two_ ? 2 : base::kDecks; }
    int track(int i) const
    {
        const auto& state = host_->state();
        if (! two_)
            return state.deckOrder.deckAt(i + 1);
        // Keep the chosen pair across hotplug. Only its reading order changes.
        const auto& pair = kPairs[state.wavePair];
        return pair[state.deckOrder.slotOf(pair[0]) < state.deckOrder.slotOf(pair[1]) ? i : 1 - i];
    }
    void focusPair()
    {
        const int selected = host_->state().selectedTrack;
        if (selected != track(0) && selected != track(1))
            host_->selectTrack(track(0));
    }
    base::CueSelection cue() const
    {
        const auto* view = host_->viewAs<MixerView>("mixer");
        return view ? view->cue : base::CueSelection {};
    }
    bool player()
    {
        const auto* d = host_->viewAs<DeckView>(kDeckView);
        if (d && (d->sample || d->plugin))
            return host_->open("track.menu");
        if (d && d->line)
            return host_->open("mixer.line");
        return host_->open(d && d->ready() && ! host_->state().shift ? kDeckScreen : "track.browse");
    }
    bool activate(int i)
    {
        auto& ui = host_->state();
        switch (i)
        {
        case 0: host_->home(); return true;
        case 1: return openBusChain(*host_, base::FxScope::Master);
        case 2: return host_->open(two_ ? "waves.four" : "waves.two");
        case 3:
            if (! two_)
                return player();
            ui.wavePair = (ui.wavePair + (ui.shift ? 5 : 1)) % static_cast<int>(std::size(kPairs));
            focusPair();
            break;
        default: ui.waveBeats = kSpans[i - 4]; break;
        }
        host_->requestRedraw();
        return true;
    }
    bool press(int k, int t)
    {
        const auto* d = host_->viewAs<DeckView>(kDeckView);
        if (d && (d->sample || d->plugin) && k == 0)
            return host_->open("track.menu");
        if (d && d->plugin && k == 3)
            return host_->open("plugin.select");
        if (d && d->line && (k == 0 || k == 3))
            return host_->open("mixer.line");
        switch (k)
        {
        case 0:
            if (d && d->ready())
                host_->command({kDeckPlay});
            break;
        case 1:
            if (d && (d->ready() || d->plugin))
                host_->command({d->plugin ? kPluginSyncKey : kDeckSyncKey, d->sync ? 0 : 1});
            break;
        case 2:
        {
            const auto hp = cue();
            host_->command({"mixer.setCue", hp.pads ^ (1 << (t - 1)), static_cast<int>(hp.input)});
            break;
        }
        case 3: return host_->open("track.browse");
        case 4:
            if (d && d->ready() && (d->loop.active || d->beat > 0))
                host_->command({kDeckLoop, static_cast<int>(d->loop.active ? base::LoopAction::Reloop :
                                                                             base::LoopAction::Auto), 32});
            break;
        }
        return true;
    }
    void legend(DrawList& dl, const UiContext& ctx, RectF r, int t, const DeckView& d, std::uint32_t ink,
                bool muted, const XfaderView* xf) const
    {
        const auto& p = ctx.palette;
        const auto y = r.y;
        FixedText<24> label;
        label.format("%d", t);
        dl.fill({26, y + 9, 36, 32}, ink, 4);
        dl.text(44, CapMid {y + 25}, Align::Centre, TextStyleId::ValueS, theme::trackLabelInk(p), label.view());
        char buf[128];
        const bool cover = d.song && d.song->cover.pixels;
        const auto title = d.song && ! d.song->info.title.empty() ? std::string_view(d.song->info.title)
                                                                  : d.name.empty() ? "No song" : d.name;
        const float x = cover ? 116 : 70;
        if (cover)
            dl.image({68, y + 5, 40, 40},
                     muted ? greyCovers_[static_cast<std::size_t>(t - 1)].get(*d.song) : d.song->cover,
                     muted ? theme::withOpacity(p.surface1, 0.60f) : p.surface1);
        const auto name = TrackTile::middleTruncate(title, 265 - x, TextStyleId::Label, ctx.measure, buf, sizeof buf);
        dl.text(x, CapMid {y + 25}, Align::Left, TextStyleId::Label, p.text1, name);
        if (two_)
        {
            const bool external = trackFlag(*host_, "routing.assign", 1);
            if (! external && xf && xf->enabled)
            {
                const bool b = (xf->groupB & (1u << (t - 1))) != 0;
                dl.text(28, CapMid {y + 60}, Align::Left, TextStyleId::BodyStrong, b ? p.warn : p.accent, b ? "B" : "A");
            }
            else
            {
                if (external)
                    label.format("OUT %d-%d", t * 2 - 1, t * 2);
                else
                    label.set("THRU");
                dl.text(28, CapMid {y + 60}, Align::Left, TextStyleId::Label, p.text2, label.view());
            }
            if (d.loop.active || d.loop.slip)
                dl.text(264, CapMid {y + 60}, Align::Right, TextStyleId::Label, p.warn, d.loop.slip ? "SLIP" : "LOOP");
        }
        if (! d.ready())
            return;
        const int left = static_cast<int>(std::ceil(std::max(0.0, d.length - d.seconds)));
        label.format("-%02d:%02d", left / 60, left % 60);
        dl.text(28, CapMid {y + (two_ ? 106 : 58)}, Align::Left, two_ ? TextStyleId::Value : TextStyleId::Label,
                left <= 30 ? p.warn : p.text1, label.view());
        if (! d.error.empty())
            label.set("READ ERROR");
        else if (d.waiting)
            label.set("BUFFERING");
        else if (muted)
            label.set("MUTED");
        else if (d.bpm() > 0)
            label.format("%.1f BPM", d.bpm());
        else
            label.set(d.searching ? "ANALYSING" : "FREE");
        dl.text(264, CapMid {y + (two_ ? 146 : 58)}, Align::Right, two_ ? TextStyleId::ValueS : TextStyleId::Label,
                muted ? p.rec : ! d.error.empty() || d.waiting ? p.warn : d.sync ? p.accent : p.text1, label.view());
        const int beat = d.beatOfBar(d.seconds);
        for (int i = 0; i < 4; ++i)
            dl.fill({28 + 60 * static_cast<float>(i), r.bottom() - (two_ ? 28 : 19), 55, two_ ? 16.0f : 10.0f},
                    beat == i ? ink : p.surface3, 2);
    }

    ScreenHost* host_;
    bool two_;
    mutable std::array<MutedCover, base::kDecks> greyCovers_;
    mutable std::array<std::unique_ptr<DeckWave>, base::kDecks> waves_;
    mutable double painted_ = -1e9;
    mutable bool moving_ = false; // follow each refresh only while a visible waveform runs
};

std::unique_ptr<Widget> makeWaves(const ScreenSpec& s, const BodyArgs& a)
{
    return std::make_unique<Waves>(a.host, s.id == "waves.two");
}
} // namespace

void registerWaves(ScreenRegistry& screens, BodyRegistry& bodies)
{
    bodies.add("Waves", &makeWaves);
    for (const bool two : {false, true})
        screens.add(ScreenSpec {.id = two ? "waves.two" : "waves.four", .title = two ? "2 WAVES" : "4 WAVES",
                                .parent = "home", .body = BodyTemplate::Full, .contextBar = ContextBarKind::Menu,
                                .rail = {}, .bodyComponent = "Waves",
                                .strip = kPerformanceStrip});
}
} // namespace gui::screens
