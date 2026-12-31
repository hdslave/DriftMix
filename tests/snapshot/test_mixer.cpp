// DriftMix performance strips and the separate OUTPUT SETTING controls.
#include "snapshot/Fixture.h"

#include "gui/core/Touch.h"
#include "gui/screens/mixer/FaderTouch.h"
#include "gui/screens/mixer/GainDb.h"
#include "gui/screens/mixer/MixerView.h"
#include "gui/core/PerformanceLayout.h"
#include "gui/theme/Theme.h"
#include "gui/widgets/ChannelStrip.h"
#include "gui/widgets/Meter.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace
{
struct Toucher
{
    snapshot::ShellFixture& fx;
    void operator()(float x, float y, int value) const
    {
        hal::ControlEvent e;
        e.kind = hal::ControlEvent::Kind::Touch;
        e.control = hal::Control::Screen;
        e.x = static_cast<std::int16_t>(std::lround(x / gui::touch::kToCanvas));
        e.y = static_cast<std::int16_t>(std::lround(y / gui::touch::kToCanvas));
        e.value = static_cast<std::int16_t>(value);
        fx.now += 10;
        fx.shell->dispatch(e, fx.now);
    }
};
} // namespace

TEST_CASE("snapshot.mixer: a first touch sets a channel fader and a drag covers its full range", "[snapshot]")
{
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->open("mixer"));
    REQUIRE(fx.shell->current().id == "home");
    const Toucher touch {fx};
    for (int t = 1; t <= base::kDecks; ++t)
    {
        const float x = (gui::layout::performance::left[static_cast<std::size_t>(t - 1)] + 22) * gui::touch::kToCanvas;
        const auto volume = [&] { return fx.values.get("track.volume", fx.shell->state().trackScope(t)); };
        fx.settle();
        touch(x, 380, gui::touch::kDown);
        CHECK(fx.shell->state().selectedTrack == t);
        CHECK(volume() > 50);
        CHECK(volume() < 80);
        touch(x, 210, gui::touch::kDrag);
        CHECK(volume() == 127);
        touch(x, 560, gui::touch::kDrag);
        CHECK(volume() == 0);
        touch(x, 380, gui::touch::kDrag);
        CHECK(volume() > 50);
        touch(x, 380, gui::touch::kUp);
    }
}

TEST_CASE("snapshot.mixer: only Cloud Pop lights the headphone cue mint", "[snapshot][theme][cue]")
{
    using gui::DrawCmd;
    using gui::theme::Skin;
    const auto skin = GENERATE(Skin::Classic, Skin::DriftOS, Skin::Dark, Skin::Light, Skin::Noir, Skin::CloudPop);
    const auto& p = gui::theme::palette(skin);
    constexpr auto mint = 0xff31f0bau, teal = 0xff005d51u;
    constexpr auto px = gui::touch::kToCanvas;
    gui::screens::MixerView mixer;
    snapshot::ShellFixture fx;
    fx.views["mixer"] = &mixer;
    fx.shell->state().skin = skin;
    for (const auto page : {"home", "waves.four", "waves.two"})
    {
        CAPTURE(page);
        REQUIRE(fx.shell->open(page));
        mixer.cue = {.pads = 1, .blend = 35};
        const auto& dl = fx.settle();
        const auto commands = dl.commands();
        const auto label = std::ranges::find_if(commands, [&](const DrawCmd& c) {
            return c.op == DrawCmd::Op::Text && dl.textOf(c) == "HP CUE";
        });
        REQUIRE(label != commands.end());
        CHECK(label->argb == (skin == Skin::CloudPop ? p.text1 : p.bg));
        const auto face = skin == Skin::CloudPop ? mint : p.warn;
        CHECK(std::ranges::any_of(commands, [&](const DrawCmd& c) {
            return c.op == DrawCmd::Op::Fill && c.argb == face && c.rect.x < label->rect.x &&
                   c.rect.right() > label->rect.x && c.rect.y < label->rect.y && c.rect.bottom() > label->rect.y;
        }));
        const auto number = std::ranges::find_if(commands, [&](const DrawCmd& c) {
            return c.op == DrawCmd::Op::Text && c.rect.x > 209 * px && c.rect.x < 300 * px && c.rect.y < 83 * px &&
                   dl.textOf(c) == "1";
        });
        REQUIRE(number != commands.end());
        CHECK(number->argb == (skin == Skin::CloudPop ? teal : p.warn));

        const auto mintKeys = [&] {
            return std::ranges::count_if(fx.settle().commands(), [](const DrawCmd& c) {
                return c.op == DrawCmd::Op::Fill && c.argb == mint;
            });
        };
        CHECK(mintKeys() == (skin == Skin::CloudPop ? 1 : 0));
        fx.shell->state().tracks[0].muted = true;
        CHECK(mintKeys() == 0);
        fx.shell->state().tracks[0].muted = false;
        mixer.cue.pads = 0;
        CHECK(mintKeys() == 0);
    }
}

TEST_CASE("snapshot.mixer: HP CUE toggles just the touched player", "[snapshot][cue]")
{
    snapshot::ShellFixture fx;
    gui::screens::MixerView mixer;
    fx.views["mixer"] = &mixer;
    int changes = 0;
    fx.onCommand = [&](const gui::UiCommand& command) {
        if (command.id != "mixer.setCue")
            return false;
        mixer.cue.pads = static_cast<std::uint16_t>(command.a);
        ++changes;
        return true;
    };
    const Toucher touch {fx};
    for (int t : {1, 4, 1})
    {
        fx.settle();
        const int before = mixer.cue.pads;
        const float x = (gui::layout::performance::left[static_cast<std::size_t>(t - 1)] + 85) * gui::touch::kToCanvas;
        touch(x, 400, gui::touch::kDown);
        touch(x, 400, gui::touch::kUp);
        CHECK(mixer.cue.pads == (before ^ (1 << (t - 1))));
    }
    CHECK(changes == 3);
    CHECK(mixer.cue.pads == 8);
}

TEST_CASE("snapshot.mixer_output: the fader moves by the finger's travel past the slop, from where it was", "[snapshot]")
{
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->open("mixer.output"));
    fx.settle();
    auto& state = fx.shell->state();
    const Toucher touch {fx};
    const auto scope = state.trackScope(2);
    fx.values.set("track.volume", scope, 64);
    fx.shell->selectTrack(2);
    const auto marker = [](int v)
    {
        return gui::meterY(gui::screens::volumeDb(static_cast<float>(v)), gui::ChannelStrip::kMeterTop,
                           gui::ChannelStrip::kMeterBottom, gui::ChannelStrip::kMeterTopDb);
    };
    const auto r = gui::ChannelStrip::meterRect(2);
    const float cx = r.x + r.w / 2, y0 = r.bottom() - 4; // far below the marker: it does not jump there
    const float y1 = y0 - gui::screens::FaderTouch::kSlop - (marker(64) - marker(80));
    touch(cx, y0, gui::touch::kDown);
    touch(cx, y1, gui::touch::kDrag);
    touch(cx, 0, gui::touch::kUp);
    // The touchscreen's pixels are 1.6 canvas units, and near 80 a step is about one: read the travel as it arrived.
    const auto q = [](float y) { return std::round(y / gui::touch::kToCanvas) * gui::touch::kToCanvas; };
    const int expected = gui::screens::volumeIndexAtY(marker(64) + q(y1) - q(y0) + gui::screens::FaderTouch::kSlop);
    CHECK(expected >= 78);
    CHECK(expected <= 82);
    CHECK(fx.values.get("track.volume", scope) == expected);
}

TEST_CASE("snapshot.mixer: the clip lamp lights at full scale, not just under it", "[snapshot]")
{
    gui::EngineFeeds feeds;
    gui::MeterSnapshot m;
    m.masterPeak = {0.9999f, 1.0f}; // −0.001 and 0 dBFS
    feeds.supply(m, gui::PlayheadSnapshot {});
    feeds.poll(1000.0, nullptr);
    const auto bus = gui::Meter::bus("master", &feeds, nullptr, 1000.0);
    CHECK_FALSE(bus.clip[0]);
    CHECK(bus.clip[1]);
}

TEST_CASE("snapshot.mixer: OUTPUT SETTING's HP meter is the headphones', its marker their real gain", "[snapshot]")
{
    gui::EngineFeeds feeds;
    gui::MeterSnapshot m;
    m.masterPeak = {0.5f, 0.5f};
    m.phonesPeak = {0.1f, 0.2f};
    const auto phones = [&]
    {
        feeds.supply(m, gui::PlayheadSnapshot {});
        feeds.poll(feeds.frames() * 1000.0 + 1000.0, nullptr);
        return gui::Meter::bus("phones", &feeds, nullptr, 0.0);
    };
    CHECK(phones().db[0] == Catch::Approx(-6.02).margin(0.01)); // a device without them: the master
    m.phones = true;
    const auto own = phones();
    CHECK(own.db[0] == Catch::Approx(-20.0).margin(0.01));
    CHECK(own.db[1] == Catch::Approx(-13.98).margin(0.01));

    // The marker: HP LEVEL 127 is 0 dB there, so 100 stands 6 dB under the master's 100.
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->open("mixer.output"));
    const auto& dl = fx.settle();
    std::vector<float> caps; // the fader caps of the two buses: 3 lpx high, across the bars
    for (const auto& c : dl.commands())
        if (c.op == gui::DrawCmd::Op::Fill && c.rect.h == 3 && c.rect.x > gui::Meter::kBusX && c.rect.w > 20)
            caps.push_back(c.rect.y + 1.5f);
    REQUIRE(caps.size() == 2);
    CHECK(caps[1] == Catch::Approx(gui::meterY(0.0f, gui::Meter::kBusTop, gui::Meter::kBusBottom)).margin(0.01));
    CHECK(caps[0] == Catch::Approx(gui::meterY(-6.0206f, gui::Meter::kBusTop, gui::Meter::kBusBottom)).margin(0.01));
}

TEST_CASE("snapshot.mixer.busFx: the mixer's DEVICE CHAIN on SEND", "[snapshot]")
{
    // MIXER's SEND row opens the DEVICE CHAIN on the send chain's first device (rackSlot), as in the app.
    snapshot::ShellFixture fx;
    fx.shell->state().rackSlot = base::FxSlot::Send;
    REQUIRE(fx.shell->open("mixer"));
    REQUIRE(fx.shell->open("mixer.busFx"));
    const auto d = fx.against("mixer_busFx");
    INFO("differing " << d.differing << " in [" << d.x0 << "," << d.y0 << " – " << d.x1 << "," << d.y1 << "]");
    CHECK(d.same());
}
