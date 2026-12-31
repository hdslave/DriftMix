// The four performance strips and their common controls.
#include "snapshot/Fixture.h"

#include "gui/core/Layout.h"
#include "gui/screens/mixer/MixerView.h"
#include "gui/screens/utility/SettingsColumns.h"
#include "gui/screens/xfader/XfaderView.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

TEST_CASE("snapshot.home: HOME matches the DriftMix performance console", "[snapshot]")
{
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->current().id == "home");
    const auto d = fx.against("home");
    INFO("differing " << d.differing << " in [" << d.x0 << "," << d.y0 << " – " << d.x1 << "," << d.y1 << "]");
    CHECK(d.same());
}

TEST_CASE("snapshot.home: SEQ and EXT use the deck number size even with the input meter", "[snapshot][theme]")
{
    using gui::theme::Skin;
    gui::screens::MixerView mixer;
    snapshot::ShellFixture fx;
    fx.views["mixer"] = &mixer;
    fx.shell->state().skin = GENERATE(Skin::Classic, Skin::DriftOS, Skin::Light, Skin::Dark, Skin::Noir, Skin::CloudPop);
    for (const int route : {0, base::LineInput::kThru})
    {
        CAPTURE(route);
        mixer.line.route = static_cast<std::uint8_t>(route);
        const auto& frame = fx.settle();
        for (const std::string_view label : {"1", "SEQ", "EXT"})
        {
            CAPTURE(label);
            const auto key = std::ranges::find_if(frame.commands(), [&](const auto& c) {
                return c.op == gui::DrawCmd::Op::Text && frame.textOf(c) == label &&
                       (label != "1" || (c.rect.y < gui::layout::bodyY && c.rect.x > 480));
            });
            REQUIRE(key != frame.commands().end());
            CHECK(gui::baseTextStyle(key->style) == gui::TextStyleId::Value);
            CHECK(key->align == gui::Align::Centre);
        }
    }
}

TEST_CASE("snapshot.home: the XFADER key follows the mix and hides the handle when off", "[snapshot]")
{
    gui::screens::XfaderView view;
    snapshot::ShellFixture fx;
    fx.views[std::string(gui::screens::kXfaderView)] = &view;
    const auto handle = [&](float position) {
        view.pos = position;
        const auto& frame = fx.settle();
        for (const auto& c : frame.commands())
            if (c.op == gui::DrawCmd::Op::Fill && c.rect.w == 12 && c.rect.h == 28 &&
                c.rect.y > 560 && c.rect.bottom() < 645 && c.rect.x > 448 && c.rect.right() < 804)
                return c.rect.x + c.rect.w / 2;
        return -1.0f;
    };
    const float left = handle(0);
    const float right = handle(1);
    REQUIRE(left > 0);
    CHECK(right > left);
    CHECK(handle(0.5f) == Catch::Approx((left + right) / 2));
    view.enabled = false;
    CHECK(handle(0.5f) < 0);
}

TEST_CASE("snapshot.home: wave icon shows the target layout including SHIFT", "[snapshot]")
{
    snapshot::ShellFixture fx;
    const auto rows = [&](bool twoWaves, bool shift) {
        fx.shell->state().twoWaves = twoWaves;
        fx.shell->state().shift = shift;
        const auto& frame = fx.settle();
        // Count the baselines across the wave icon, excluding the key face and individual peaks.
        return std::ranges::count_if(frame.commands(), [](const auto& c) {
            return c.op == gui::DrawCmd::Op::Fill && c.rect.x > 1124 && c.rect.right() < 1264 &&
                   c.rect.y > 560 && c.rect.bottom() < 645 && c.rect.w > 25 && c.rect.w < 40;
        });
    };
    CHECK(rows(false, false) == 4);
    CHECK(rows(false, true) == 2);
    CHECK(rows(true, false) == 2);
    CHECK(rows(true, true) == 4);
}

TEST_CASE("snapshot.home: MUTE shows a status badge without the default STOP SOUND label", "[snapshot]")
{
    snapshot::ShellFixture fx;
    auto& state = fx.shell->state();
    state.padMuteView = gui::UiState::PadMuteView::Mute;
    const auto hasStatusText = [&fx](std::string_view text) {
        return std::ranges::any_of(fx.dl.commands(), [&](const auto& c) {
            return c.op == gui::DrawCmd::Op::Text && c.rect.y < gui::layout::statusH && fx.dl.textOf(c) == text;
        });
    };

    fx.settle();
    CHECK(hasStatusText("MUTE"));
    CHECK_FALSE(hasStatusText("STOP SOUND"));

    fx.values.set("track.muteMode", state.trackScope(1), 1);
    fx.settle();
    CHECK(hasStatusText("SOUND 15 \xC2\xB7 STEPS 1"));
}

TEST_CASE("snapshot.home: switching sources keeps the mixer controls bound to the selected channel", "[snapshot]")
{
    snapshot::ShellFixture fx;
    auto& state = fx.shell->state();
    for (int t = 1; t <= base::kDecks; ++t)
    {
        const int types[] = {5, 4, 0, 5};
        fx.values.set("track.type", state.trackScope(t), static_cast<float>(types[t - 1]));
        fx.shell->selectTrack(t);
        fx.settle();
        const auto& columns = fx.shell->strip().model().columns;
        CHECK(columns[0].spec == fx.values.spec("track.volume"));
        CHECK(columns[1].spec == fx.values.spec("track.eqLow"));
        CHECK(columns[2].spec == fx.values.spec("track.eqMid"));
        CHECK(columns[3].spec == fx.values.spec("track.eqHigh"));
        CHECK(columns[5].spec == fx.values.spec("project.masterVolume"));
        fx.shell->dispatch({hal::ControlEvent::Kind::Turn, hal::knob(1), -1}, ++fx.now);
        CHECK(fx.values.get("track.volume", state.trackScope(t)) == 99);
        CHECK(fx.values.get("seq.transpose", state.trackScope(t)) == 0);
    }
}

TEST_CASE("snapshot.home: the performance surface refreshes at 25 Hz while idle", "[snapshot]")
{
    snapshot::ShellFixture fx;
    fx.settle();
    CHECK_FALSE(fx.shell->dirty(fx.now + 39));
    CHECK(fx.shell->dirty(fx.now + 40));
}
