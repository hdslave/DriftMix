// The four performance strips and their common controls.
#include "snapshot/Fixture.h"

#include "gui/core/Layout.h"
#include "gui/screens/utility/SettingsColumns.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <vector>

TEST_CASE("snapshot.home: HOME matches the DriftMix performance console", "[snapshot]")
{
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->current().id == "home");
    const auto d = fx.against("home");
    INFO("differing " << d.differing << " in [" << d.x0 << "," << d.y0 << " – " << d.x1 << "," << d.y1 << "]");
    CHECK(d.same());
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
