// XFADER (freesp16) in the Frame area (app/views/frame/XfaderViews.cpp): the xf.* values — HP A / HP B / AUTO
// LENGTH / TOUCH STRIP kept as preferences, the fader for the session only — the view "xfader" toggling a track's
// group in the pattern (undoable).
#include "app/EngineHost.h"
#include "app/GuiHost.h"
#include "app/MidiHost.h"
#include "app/SettingsValues.h"
#include "app/UiRouter.h"
#include "app/views/Areas.h"
#include "gui/core/Shell.h"
#include "gui/core/Touch.h"
#include "gui/screens/mixer/MixerView.h"
#include "platform/shared/midi/LoopbackMidi.h"

#include "domain/SceneOps.h"
#include "edit/CommandBus.h"
#include "gui/screens/xfader/XfaderView.h"
#include "model/Project.h"
#include "services/store/ModelCodec.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

namespace
{
struct Rig
{
    edit::CommandBus bus;
    app::SettingsValues settings;
    app::AppContext context;
    app::UiRouter router;
    Rig()
    {
        context.bus = &bus;
        context.settings = &settings;
        app::registerFrameArea(router, context);
    }
};
std::string text(app::UiRouter& r, std::string_view key)
{
    char buf[32];
    const auto* s = r.values().spec(key);
    REQUIRE(s != nullptr);
    REQUIRE(s->format != nullptr);
    const int n = s->format(s->ctx, r.values().get(key, 0), buf, sizeof buf);
    return std::string(buf, static_cast<std::size_t>(n));
}
} // namespace

TEST_CASE("XFADER views: the xf.* values, the preferences, the fader for the session")
{
    Rig r;
    auto& v = r.router.values();
    REQUIRE(v.spec("xf.pos") != nullptr);
    CHECK(v.get("xf.pos", 0) == 50.0f); // centered
    CHECK(text(r.router, "xf.hpA") == "OFF");
    CHECK(text(r.router, "xf.autoLen") == "4 BEATS");
    v.set("xf.pos", 0, 38.0f);
    v.set("xf.hpA", 0, 100.0f);
    v.set("xf.autoLen", 0, 1.0f);
    CHECK(text(r.router, "xf.pos") == "38");
    CHECK(text(r.router, "xf.hpA") == "4.0 kHz");
    CHECK(text(r.router, "xf.autoLen") == "8 BEATS");
    CHECK(r.settings.text("xf.hpA") == "100");
    CHECK(r.settings.text("xf.autoLen") == "1");
    CHECK(r.settings.text("xf.pos").empty()); // not saved: every start is centered
    CHECK(v.get("xf.enabled", 0) == 1.0f); // XFADER ON by default …
    v.set("xf.enabled", 0, 0.0f);
    CHECK(r.settings.text("xf.enabled") == "0"); // … and its state kept
    CHECK(text(r.router, "xf.enabled") == "OFF");
    v.set("xf.resA", 0, 40.0f); // each group's resonance, kept
    CHECK(text(r.router, "xf.resA") == "40 %");
    CHECK(r.settings.text("xf.resA") == "40");
}

TEST_CASE("XFADER views: a tap moves the track to the other group of the pattern, one undo step")
{
    Rig r;
    const auto* view = static_cast<const gui::screens::XfaderView*>(r.router.view(gui::screens::kXfaderView));
    REQUIRE(view != nullptr);
    REQUIRE(view->toggle);
    CHECK(view->groupB == 0b1100);
    const auto& patterns = r.bus.project().scenes[0].patterns;
    for (const auto& pattern : patterns)
        for (int t = 0; t < base::kTracks; ++t)
            CHECK(pattern.xfadeB[static_cast<std::size_t>(t)] == (t == 2 || t == 3));
    view->toggle(0);
    CHECK(r.bus.project().scenes[0].patterns[0].xfadeB[0]);
    CHECK(((view->groupB >> 0) & 1u) != 0);
    REQUIRE(r.bus.undo());
    CHECK_FALSE(r.bus.project().scenes[0].patterns[0].xfadeB[0]);
    REQUIRE(r.bus.execute(domain::scenes::setXfadeGroup(r.bus.project(), 0, 0, 1, true)));
    REQUIRE(r.bus.execute(domain::scenes::setXfadeGroup(r.bus.project(), 0, 0, 2, false)));
    REQUIRE(r.bus.execute(domain::scenes::resetTrack(r.bus.project(), 0, 2, true)));
    CHECK(patterns[0].xfadeB[1]);
    CHECK(patterns[0].xfadeB[2]);
    REQUIRE(r.bus.undo());
    CHECK_FALSE(patterns[0].xfadeB[2]);
    REQUIRE(r.bus.execute(domain::scenes::resetPattern(r.bus.project(), 0, 0)));
    CHECK_FALSE(patterns[0].xfadeB[1]);
    CHECK(patterns[0].xfadeB[2]);
}

TEST_CASE("XFADER views: saved patterns retain every combination of the four deck sides")
{
    for (unsigned mask = 0; mask <= base::kDeckMask; ++mask)
    {
        model::Pattern pattern;
        for (int t = 0; t < base::kDecks; ++t)
            pattern.xfadeB[static_cast<std::size_t>(t)] = (mask & (1u << t)) != 0;
        model::Pattern loaded;
        services::store::DecodeReport report;
        services::store::fromCbor(services::store::toCbor(pattern), loaded, report);
        CHECK(report.warnings.empty());
        CHECK(loaded.xfadeB == pattern.xfadeB);
    }
}

TEST_CASE("performance views: XY FX and XFADER share one touch strip")
{
    Rig r;
    auto& v = r.router.values();
    v.set("xf.strip", 0, 1.0f);
    v.set("xy.strip", 0, 1.0f);
    CHECK(v.get("xy.strip", 0) == 1.0f);
    CHECK(v.get("xf.strip", 0) == 0.0f);
    CHECK(r.settings.text("xf.strip") == "0");

    v.set("xf.strip", 0, 1.0f);
    CHECK(v.get("xy.strip", 0) == 0.0f);
    CHECK(v.get("xf.strip", 0) == 1.0f);
    CHECK(r.settings.text("xy.strip") == "0");
}

TEST_CASE("DriftMix Link Cue needs a phones bus, preserves deck cues and leaves sync alone", "[driftmix]")
{
    edit::CommandBus bus;
    app::SettingsValues settings;
    settings.attachProject(&bus);
    app::EngineHost engine(10, 2, 44100.0, app::EngineHost::ChannelMap::UnitCodecs);
    engine.sync().installProject(bus.project());
    platform::shared::LoopbackMidiSystem system(0);
    const auto map = base::threads::desktopThreadMap();
    app::MidiHost midi(system, engine, map, settings, &bus);
    app::AppContext ctx;
    ctx.bus = &bus;
    ctx.engine = &engine;
    ctx.settings = &settings;
    app::UiRouter router;
    app::registerFrameArea(router, ctx);
    const auto view = [&] { return static_cast<const gui::screens::MixerView*>(router.view("mixer")); };
    constexpr int link = static_cast<int>(base::CueInput::Link);
    REQUIRE(view());
    CHECK_FALSE(view()->linkAvailable);
    CHECK_FALSE(router.command({"mixer.setCue", 0, link}));
    ctx.midi = &midi;
    REQUIRE(view()->linkAvailable);
    const auto before = midi.wanted();
    CHECK_FALSE(before.linkCue);
    REQUIRE(router.command({"mixer.cueBlend", 35}));
    REQUIRE(router.command({"mixer.setCue", 5, link}));
    CHECK(view()->cue.pads == 5);
    CHECK(view()->cue.blend == 35);
    CHECK(midi.wanted().linkCue);
    CHECK(midi.wanted().syncSource == before.syncSource);
    CHECK(midi.wanted().pdjl == before.pdjl);
    CHECK_FALSE(router.command({"mixer.setCue", 0, link + 1}));
    REQUIRE(router.command({"mixer.setCue", 5, static_cast<int>(base::CueInput::In1)}));
    CHECK_FALSE(midi.wanted().linkCue);
    CHECK(view()->cue.pads == 5);
    REQUIRE(router.command({"mixer.setCue", 0, 0}));
    CHECK_FALSE(view()->cue.active());
    const auto guiHost = std::make_unique<app::GuiHost>(bus, &engine, "", std::filesystem::path{}, ctx);
    auto& shell = guiHost->shell();
    REQUIRE(shell.open("mixer.cue"));
    gui::DrawList dl;
    double now = 1000;
    shell.frame(dl, now);
    const auto tap = [&](float x)
    {
        using Kind = hal::TouchEvent::Kind;
        for (auto kind : {Kind::Down, Kind::Up})
            guiHost->touch({kind, static_cast<int>(std::lround(x / gui::touch::kToCanvas)),
                            static_cast<int>(std::lround(590 / gui::touch::kToCanvas))},
                           ++now);
        dl.clear();
        shell.frame(dl, now += 300);
    };
    const auto drew = [&](std::string_view label)
    {
        return std::ranges::any_of(dl.commands(), [&](const auto& cmd)
                                   { return cmd.op == gui::DrawCmd::Op::Text && dl.textOf(cmd) == label; });
    };
    REQUIRE(drew("LINK CUE"));
    REQUIRE(drew("LINK SEND"));
    tap(120);
    REQUIRE(midi.wanted().linkCue);
    CHECK(drew("WAITING FOR LINK PLAYER")); // the next MIDI frame will start the listener
    tap(120);
    CHECK_FALSE(midi.wanted().linkCue);
    tap(120);
    tap(490);
    CHECK(engine.engine().cueSelection().input == base::CueInput::In1);
    tap(120);
    tap(1150);
    CHECK_FALSE(engine.engine().cueSelection().active());
    engine::AudioTopology mainOnly;
    engine.engine().outputs().setTopology(mainOnly);
    CHECK_FALSE(view()->linkAvailable);
    CHECK_FALSE(router.command({"mixer.setCue", 0, link}));
    tap(120);
    CHECK_FALSE(midi.wanted().linkCue);
}
