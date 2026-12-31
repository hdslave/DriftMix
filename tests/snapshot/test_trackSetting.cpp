// TRACK SETTING uses one row of four deck tracks beside the MASTER meter.
#include "snapshot/Screens.h"

#include "gui/core/Layout.h"
#include "gui/core/Touch.h"

TEST_CASE("snapshot.trackSetting: TRACK SETTING matches the reference frame", "[snapshot]")
{
    snapshot::ShellFixture fx;
    snapshot::checkScreen(fx, "trackSetting", "trackSetting");
}

// Menu pages use TRACKS to return home. The DJ header has four deck selectors in its place.
TEST_CASE("snapshot.trackSetting: the first menu key returns home or picks deck one on performance pages",
          "[snapshot][theme]")
{
    const auto tapFirst = [](snapshot::ShellFixture& fx, gui::RectF b) {
        hal::ControlEvent e;
        e.kind = hal::ControlEvent::Kind::Touch;
        e.control = hal::Control::Screen;
        e.x = static_cast<std::int16_t>((b.x + b.w / 2) / gui::touch::kToCanvas);
        e.y = static_cast<std::int16_t>((b.y + b.h / 2) / gui::touch::kToCanvas);
        for (const auto value : {gui::touch::kDown, gui::touch::kUp})
        {
            e.value = value;
            fx.shell->dispatch(e, fx.now);
        }
        fx.settle();
    };
    for (const auto page : {"trackSetting", "sceneManager", "mixer.output"})
    {
        CAPTURE(page);
        snapshot::ShellFixture fx;
        fx.shell->selectTrack(base::kDecks);
        REQUIRE(fx.shell->open(page));
        fx.settle();
        tapFirst(fx, gui::layout::menuButton(0));
        CHECK(fx.shell->current().id == "home");
        CHECK(fx.shell->state().selectedTrack == base::kDecks);
    }
    for (const auto page : {"home", "mixer", "waves.four", "utility", "project"})
    {
        CAPTURE(page);
        snapshot::ShellFixture fx;
        fx.shell->selectTrack(base::kDecks);
        REQUIRE(fx.shell->open(page));
        fx.settle();
        constexpr float px = gui::touch::kToCanvas;
        tapFirst(fx, {303 * px, 31 * px, 85 * px, 52 * px});
        CHECK(fx.shell->current().id == "track.browse"); // deck 1 is empty
        CHECK(fx.shell->state().selectedTrack == 1);
    }
}
