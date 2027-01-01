// DECK tracks for the screens: the selected track's song (gui/screens/trackmenu/DeckView.h) over the deck host, its
// buttons as commands on it, and its XY pad.
#include "app/DeckHost.h"
#include "app/SampleHost.h"
#include "gui/core/ScreenHost.h"
#include "app/EngineHost.h"
#include "app/XyPad.h"
#include "app/views/track/TrackShared.h"

#include "dsp/SongPeaks.h"
#include "edit/CommandBus.h"
#include "gui/screens/trackmenu/DeckView.h"
#include "gui/screens/xyfx/XyPadSurface.h"
#include "model/Project.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace app::track
{
namespace
{
static_assert(gui::screens::DeckView::Wave::kWhole == dsp::SongPeaks::kOverview);
static_assert(gui::screens::kDeckDevices == model::DeckTrack::kMaxDevices);
constexpr double kSeekCoarse = 1.0, kSeekFine = 0.05; // seconds a detent

struct DeckPart : std::enable_shared_from_this<DeckPart>
{
    explicit DeckPart(Shared& s) : sh(s) {}
    Shared& sh;
    gui::screens::DeckView view;

    bool line(int track) const
    {
        return base::deckIndex(track) && sh.ctx.engine && sh.ctx.engine->engine().lineInput().route == track + 1;
    }
    DeckStatus status() const
    {
        if (line(sh.track()))
            return {};
        return sh.ctx.decks != nullptr ? sh.ctx.decks->status(sh.scene(), sh.track()) : DeckStatus {};
    }
    gui::screens::DeckOverview overview;
    const gui::screens::DeckView* fill() { return describe(view, sh.track()); }
    const gui::screens::DeckOverview* all()
    {
        for (int t = 0; t < base::kDecks; ++t)
            describe(overview[static_cast<std::size_t>(t)], t);
        return &overview;
    }
    const gui::screens::DeckView* describe(gui::screens::DeckView& out, int track)
    {
        using State = gui::screens::DeckView::State;
        const auto s = sh.ctx.decks ? sh.ctx.decks->status(sh.scene(), track) : DeckStatus {};
        out = {};
        if (line(track))
        {
            out.line = true;
            out.name = "STEREO IN 1-2";
            out.track = track + 1;
            return &out;
        }
        if (base::deckIndex(track))
        {
            const auto& project = sh.project();
            const auto& channel = project.scenes[static_cast<std::size_t>(sh.scene())].tracks[static_cast<std::size_t>(track)];
            if (channel.type != model::TrackType::Deck)
            {
                out.track = track + 1;
                out.sample = channel.type == model::TrackType::Sample;
                out.plugin = channel.type == model::TrackType::Plugin;
                if (out.plugin && sh.ctx.engine)
                {
                    out.sync = (sh.ctx.engine->engine().pluginSync() & (1u << track)) != 0;
                    const auto& feed = sh.ctx.engine->shownFeed();
                    if (out.sync && feed.playing)
                        out.syncDeck = feed.clockLeader + 1;
                }
                out.name = channel.name;
                if (out.name.empty() && out.plugin)
                    out.name = channel.plugin.name.empty() ? channel.plugin.id : channel.plugin.name;
                if (out.name.empty() && out.sample)
                    if (const auto* ref = project.sample(channel.playback.sample))
                        out.name = ref->name.empty() ? ref->path : ref->name;
                return &out;
            }
        }
        out.state = s.load == DeckStatus::Load::Empty     ? State::Empty
                     : s.load == DeckStatus::Load::Loading ? State::Loading
                     : s.load == DeckStatus::Load::Ready   ? State::Ready
                                                           : State::Failed;
        out.name = s.name;
        if (s.file && sh.ctx.samples)
            out.song = sh.ctx.samples->songCards().find(*s.file, true, [weak = weak_from_this()] {
                if (auto part = weak.lock(); part && part->sh.ctx.host)
                    part->sh.ctx.host->requestRedraw();
            });
        out.error = s.error;
        out.playing = s.playing;
        out.waiting = s.waiting;
        out.cueing = s.cueing;
        out.held = s.held;
        out.padActive = s.padActive;
        out.key = s.key;
        out.speed = s.speed;
        out.bend = s.bend;
        out.beat = s.sampleRate > 0 ? s.grid.beat / s.sampleRate : 0.0;
        out.downbeat = s.sampleRate > 0 ? s.grid.downbeat / s.sampleRate : 0.0;
        out.markedBar = s.markedBar;
        out.searching = ! s.grid.known() && ! s.analysed;
        out.hotCues.fill(gui::screens::DeckView::kNoCue);
        const auto& scene = sh.ctx.bus->project().scenes[static_cast<std::size_t>(sh.scene())];
        const auto& deck = scene.tracks[static_cast<std::size_t>(track)].deck;
        out.sync = deck.sync;
        out.quantize = deck.quantize;
        out.nudge = deck.nudge;
        out.cue = s.seconds(deck.cue);
        for (const auto& c : deck.hotCues)
            if (c.pad >= 0 && c.pad < base::kPads)
                out.hotCues[static_cast<std::size_t>(c.pad)] = s.seconds(c.frame);
        out.strip = sh.ctx.decks != nullptr ? static_cast<int>(sh.ctx.decks->strip(track)) : 0;
        out.track = track + 1;
        out.seconds = s.seconds(s.position);
        const auto seconds = [&](std::int64_t f) { return f < 0 ? -1.0 : s.seconds(f); };
        out.loop = {seconds(s.loop.in), seconds(s.loop.out), seconds(s.loop.returning),
                    s.loop.active, s.loop.slip, s.loop.error};
        out.length = s.seconds(s.frames);
        out.tempo = s.tempo;
        if (s.peaks != nullptr)
            out.wave = {s.peaks->columns(), s.peaks->overview(), s.peaks->count(), s.peaks->known(),
                         s.sampleRate / static_cast<double>(s.peaks->framesPerColumn())};
        return &out;
    }
    bool play()
    {
        const auto s = status();
        if (s.load != DeckStatus::Load::Ready)
            return false;
        sh.ctx.decks->setPlaying(sh.scene(), sh.track(), s.cueing || ! s.playing); // PLAY during CUE keeps it playing
        return true;
    }
    // A command on the loaded song.
    template <typename Do>
    auto with(Do act)
    {
        return [this, act](const gui::UiCommand& c) {
            if (status().load != DeckStatus::Load::Ready)
                return false;
            act(*sh.ctx.decks, sh.scene(), sh.track(), c);
            return true;
        };
    }
    // Something held on the loaded song (a = 1). Its end (a = 0) always arrives: another track may be selected by now.
    template <typename Do>
    auto held(Do act)
    {
        return [this, act](const gui::UiCommand& c) {
            if (sh.ctx.decks == nullptr || (c.a != 0 && status().load != DeckStatus::Load::Ready))
                return false;
            act(*sh.ctx.decks, sh.scene(), sh.track(), c.a != 0);
            return true;
        };
    }
    bool seek(double seconds)
    {
        const auto s = status();
        if (s.load != DeckStatus::Load::Ready)
            return false;
        const auto frame = static_cast<std::int64_t>(std::llround(std::max(0.0, seconds) * s.sampleRate));
        sh.ctx.decks->seek(sh.scene(), sh.track(), std::min(frame, s.frames));
        return true;
    }
};

// deck.strip and deck.sync, which are more than a value of the project, and the pad's own.
class DeckValues final : public gui::ParamSource
{
public:
    explicit DeckValues(UiRouter& router, Shared& s) : router_(router), sh_(s), none_(nothing())
    {
        strip_.label = "STRIP";
        strip_.kind = gui::ColumnSpec::Kind::Enum;
        strip_.maxValue = 2;
        strip_.coarseStep = strip_.fineStep = 1;
        strip_.format = [](const void*, float v, char* buf, int n) noexcept {
            constexpr const char* kLabels[] = {"OFF", "SEARCH", "JOG"};
            return std::snprintf(buf, static_cast<std::size_t>(std::max(0, n)), "%s",
                                 kLabels[std::clamp(static_cast<int>(std::lround(v)), 0, 2)]);
        };
    }
    XyPad* pad() const { return sh_.ctx.decks != nullptr ? sh_.ctx.decks->pad(sh_.scene(), sh_.track()) : nullptr; }
    const gui::screens::XyFxView& padView() const { return (pad() != nullptr ? *pad() : none_).view(); }

    const gui::ColumnSpec* spec(std::string_view key) const override
    {
        return key == gui::screens::kDeckStripKey ? &strip_ : none_.spec(key);
    }
    float get(std::string_view key, std::uint16_t scope) const override
    {
        if (key == gui::screens::kDeckStripKey)
            return sh_.ctx.decks != nullptr ? static_cast<float>(sh_.ctx.decks->strip(sh_.track())) : 0.0f;
        return (pad() != nullptr ? *pad() : none_).get(key, scope);
    }
    void set(std::string_view key, std::uint16_t scope, float value) override
    {
        if (sh_.ctx.decks == nullptr)
            return;
        if (key == gui::screens::kDeckXyKeys.touch)
            return sh_.ctx.decks->touchPad(sh_.scene(), sh_.track(), value >= 0.5f);
        if (key != gui::screens::kDeckStripKey)
        {
            if (auto* p = pad())
                p->set(key, scope, value);
            return;
        }
        const auto mode = static_cast<DeckHost::Strip>(std::clamp(static_cast<int>(std::lround(value)), 0, 2));
        sh_.ctx.decks->setStrip(sh_.track(), mode);
        if (mode != DeckHost::Strip::Off)
            for (const std::string_view other : {"xf.strip", "xy.strip"}) // one at a time has the strip
                if (router_.values().spec(other) != nullptr && router_.values().get(other, 0) >= 0.5f)
                    router_.values().set(other, 0, 0.0f);
    }
    bool lockOf(std::string_view, std::uint16_t, int, float&) const override { return false; }
    void setLock(std::string_view, std::uint16_t, int, float) override {}

private:
    static XyPad::Home nothing() // of a track without a song: the defaults, for the screen's sake
    {
        XyPad::Home h;
        h.prefix = "deck.xy.";
        h.text = [](std::string_view) { return std::string(); };
        h.setText = [](std::string_view, const std::string&) {};
        h.send = [](engine::fxbank::XyField, float, int) { return true; };
        h.feed = [] { return std::optional<XyPad::Feed>(); };
        return h;
    }
    UiRouter& router_;
    Shared& sh_;
    XyPad none_;
    gui::ColumnSpec strip_;
};
} // namespace

void registerDeck(UiRouter& r, Shared& sh)
{
    namespace screens = gui::screens;
    auto part = std::make_shared<DeckPart>(sh);
    auto values = std::make_shared<DeckValues>(r, sh);
    r.addView(screens::kDeckOverview, [part] { return static_cast<const void*>(part->all()); });
    r.addView(screens::kDeckView, [part] { return static_cast<const void*>(part->fill()); });
    r.addValues("deck.xy.", values.get());
    r.addValues(screens::kDeckStripKey, values.get());
    r.addView(screens::kDeckXyView, [values] { return static_cast<const void*>(&values->padView()); });
    using Command = gui::UiCommand;
    r.addCommand(screens::kDeckRestart,
                 part->with([](DeckHost& d, int scene, int track, const Command&) { d.seek(scene, track, 0); }));
    r.addCommand(screens::kDeckCue,
                 part->held([](DeckHost& d, int scene, int track, bool down) { d.cue(scene, track, down); }));
    r.addCommand(screens::kDeckBeatOne, [part](const Command& c) {
        auto& s = part->sh;
        return s.ctx.decks != nullptr && s.ctx.decks->markBeatOne(s.scene(), s.track(), c.a != 0);
    });
    r.addCommand(screens::kDeckLoop, part->with([](DeckHost& d, int scene, int track, const Command& c) {
        if (c.a >= 0 && c.a <= static_cast<int>(base::LoopAction::Auto))
            d.loop(scene, track, static_cast<base::LoopAction>(c.a), c.b);
    }));
    r.addCommand(screens::kDeckHotHold, [part](const Command& c) {
        auto& trackState = part->sh;
        if (trackState.ctx.decks == nullptr || (c.a != 0 && part->status().load != DeckStatus::Load::Ready))
            return false;
        trackState.ctx.decks->holdHotCue(trackState.scene(), trackState.track(), c.b, c.a != 0);
        return true;
    });
    r.addCommand(screens::kDeckHotCue, part->with([](DeckHost& d, int scene, int track, const Command& c) {
        c.b != 0 ? d.clearHotCue(scene, track, c.a) : d.hotCue(scene, track, c.a);
    }));
    r.addCommand(screens::kDeckKey, part->with([](DeckHost& d, int scene, int track, const Command& c) {
        d.setKey(scene, track, c.a);
    }));
    r.addCommand(screens::kDeckGrab,
                 part->held([](DeckHost& d, int scene, int track, bool on) { d.grab(scene, track, on); }));
    r.addCommand(screens::kDeckDrag, part->with([part](DeckHost& d, int scene, int track, const Command& c) {
        d.drag(scene, track, part->status().sampleRate * c.a / screens::kDeckDragSpan);
    }));
    r.addCommand(screens::kPluginSyncKey, [part](const Command& c) {
        auto* host = part->sh.ctx.engine;
        const auto* channel = part->fill();
        if (! host || ! channel->plugin)
            return false;
        auto& engine = host->engine();
        const auto bit = 1u << (channel->track - 1);
        const auto mask = engine.pluginSync();
        engine.setPluginSync(static_cast<std::uint16_t>(c.a ? mask | bit : mask & ~bit));
        return true;
    });
    r.addCommand(screens::kDeckSyncKey, part->with([](DeckHost& d, int scene, int track, const Command& c) {
        d.setSync(scene, track, c.a != 0);
    }));
    r.addCommand(screens::kDeckTransport, part->with([](DeckHost& d, int scene, int track, const Command& c) {
        d.transport(scene, track, c.a != 0);
    }));
    r.addCommand(screens::kDeckPlay, [part](const gui::UiCommand&) { return part->play(); });
    r.addCommand(screens::kDeckSeek, [part](const gui::UiCommand& c) {
        const auto s = part->status();
        return part->seek(s.seconds(s.frames) * std::clamp(c.a, 0, screens::kDeckSeekSpan) / screens::kDeckSeekSpan);
    });
    r.addCommand(screens::kDeckJump, [part](const gui::UiCommand& c) {
        const auto s = part->status();
        if (s.load != DeckStatus::Load::Ready || ! s.grid.known())
            return false;
        part->sh.ctx.decks->jumpBeats(part->sh.scene(), part->sh.track(), std::clamp(c.a, -16, 16));
        return true;
    });
    r.addCommand(screens::kDeckSeekBy, [part](const gui::UiCommand& c) {
        const auto s = part->status();
        return part->seek(s.seconds(s.position) + c.a * (c.b != 0 ? kSeekFine : kSeekCoarse));
    });
}
} // namespace app::track
