// The dock marks heard values beside set values. OUTPUT SETTING shows a cap for
// volume and a dot for PAN. Live changes wake only screens showing those values.
#include "snapshot/Fixture.h"

#include "gui/theme/ClassicMixer.h"
#include "gui/theme/Theme.h"
#include "gui/widgets/ChannelStrip.h"

#include <catch_amalgamated.hpp>

#include <cmath>
#include <string>

namespace
{
void live(snapshot::ShellFixture& fx, std::string_view key, int track, float v)
{
    fx.values.live[{std::string(key), fx.shell->state().trackScope(track)}] = v;
    ++fx.values.liveChanges;
}

std::uint32_t accentOf(const snapshot::ShellFixture& fx, bool mixer)
{
    const auto skin = fx.shell->state().skin;
    return (mixer ? gui::theme::mixerPalette(skin) : gui::theme::palette(skin)).accent;
}

// Accent fills w × h (to 0.01) inside x0 … x1, with their top inside y0 … y1.
int fills(const gui::DrawList& dl, std::uint32_t ink, float w, float h, float x0, float x1, float y0 = 0,
          float y1 = 800)
{
    int n = 0;
    for (const auto& c : dl.commands())
        n += c.op == gui::DrawCmd::Op::Fill && c.argb == ink && std::fabs(c.rect.w - w) < 0.01f &&
                     std::fabs(c.rect.h - h) < 0.01f && c.rect.x >= x0 && c.rect.right() <= x1 && c.rect.y >= y0 &&
                     c.rect.y <= y1
                 ? 1
                 : 0;
    return n;
}
int dockTicks(const snapshot::ShellFixture& fx, bool mixer = false)
{
    return fills(fx.dl, accentOf(fx, mixer), 4, 12, 0, 1280, 724, 744); // on a strip column's value track
}
bool drawsText(const gui::DrawList& dl, std::string_view text)
{
    for (const auto& c : dl.commands())
        if (c.op == gui::DrawCmd::Op::Text && dl.textOf(c) == text)
            return true;
    return false;
}

// A strip's marks within its own x range.
struct StripMarks
{
    int cap = 0, dots = 0;
    int total() const { return cap + dots; }
};
StripMarks stripMarks(const snapshot::ShellFixture& fx, int t)
{
    const auto ink = accentOf(fx, true);
    const auto r = gui::ChannelStrip::rect(t);
    return {fills(fx.dl, ink, gui::ChannelStrip::kBarsW + 2, 3, r.x, r.right()),
            fills(fx.dl, ink, 6, 6, r.x, r.right())};
}
} // namespace

TEST_CASE("track live marks: the HOME and PLAYBACK docks show the heard value beside the set one",
          "[snapshot][track-live]")
{
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->open("home"));
    fx.settle();
    CHECK(dockTicks(fx) == 0); // no live values: the dock as before

    live(fx, "track.volume", 1, 100.0f); // heard at the set value (VOLUME 100): nothing to mark
    fx.settle();
    CHECK(dockTicks(fx) == 0);
    CHECK_FALSE(fx.shell->dirty(fx.now + 10));

    live(fx, "track.volume", 1, 40.0f); // a modulation, a lock or a motion lane moves it
    CHECK(fx.shell->dirty(fx.now + 10)); // the serial changed: a redraw
    fx.settle();
    CHECK(dockTicks(fx) == 1);
    CHECK(drawsText(fx.dl, "100")); // the readout stays the set value
    CHECK_FALSE(drawsText(fx.dl, "40"));

    live(fx, "playback.pitch", 1, -5.0f); // PITCH only on PLAYBACK
    fx.settle();
    CHECK(dockTicks(fx) == 1);
    REQUIRE(fx.shell->open("track.playback"));
    fx.settle();
    CHECK(dockTicks(fx) == 1);

    live(fx, "track.volume", 2, 10.0f); // another track's: not on the selected track's dock
    REQUIRE(fx.shell->open("home"));
    fx.settle();
    CHECK(dockTicks(fx) == 1);
}

TEST_CASE("track live marks: OUTPUT SETTING marks the heard fader and PAN",
          "[snapshot][track-live]")
{
    snapshot::ShellFixture fx;
    live(fx, "track.volume", 3, 60.0f);
    live(fx, "track.pan", 3, 40.0f);
    // OUTPUT SETTING: the fader and PAN (it has no SEND ring).
    REQUIRE(fx.shell->open("mixer.output"));
    fx.settle();
    CHECK(stripMarks(fx, 3).cap == 1);
    CHECK(stripMarks(fx, 3).dots == 1);
    CHECK(stripMarks(fx, 4).total() == 0);
}

TEST_CASE("track live marks: HOME and OUTPUT SETTING redraw for their own heard values, not an FX knob's",
          "[snapshot][track-live]")
{
    snapshot::ShellFixture fx;
    for (const char* screen : {"home", "mixer.output"})
    {
        CAPTURE(screen);
        REQUIRE(fx.shell->open(screen));
        live(fx, "track.volume", 1, 40.0f); // a mark on the screen: its live values are watched
        live(fx, "track.volume", 3, 60.0f);
        fx.settle();
        REQUIRE_FALSE(fx.shell->dirty(fx.now + 10));
        const bool home = std::string_view(screen) == "home";
        ++fx.values.liveChangesOf["fx1.p1"]; // an LFO on an FX knob of the selected track
        if (! home)
            ++fx.values.liveChangesOf["playback.pitch"]; // PLAYBACK only
        CHECK_FALSE(fx.shell->dirty(fx.now + 10)); // nothing here shows them: no redraw
        ++fx.values.liveChangesOf[home ? "track.volume" : "track.pan"];
        CHECK(fx.shell->dirty(fx.now + 10));
        fx.settle();
    }
}

TEST_CASE("track live marks: HOME redraws for the selected track's heard values, not another track's",
          "[snapshot][track-live]")
{
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->open("home"));
    live(fx, "track.volume", 1, 40.0f);
    fx.settle();
    REQUIRE_FALSE(fx.shell->dirty(fx.now + 10));
    const auto at = [&](int track) {
        return std::pair {std::string("track.volume"), fx.shell->state().trackScope(track)};
    };
    ++fx.values.liveChangesAt[at(3)]; // track 3's VOLUME moves
    CHECK_FALSE(fx.shell->dirty(fx.now + 10));
    ++fx.values.liveChangesAt[at(1)]; // the selected track's
    CHECK(fx.shell->dirty(fx.now + 10));
    fx.settle();
    REQUIRE(fx.shell->open("mixer.output")); // separate strips watch every channel
    fx.settle();
    REQUIRE_FALSE(fx.shell->dirty(fx.now + 10));
    ++fx.values.liveChangesAt[at(3)];
    CHECK(fx.shell->dirty(fx.now + 10));
}

TEST_CASE("track live marks: OUTPUT SETTING follows volume and pan but has no SEND ring",
          "[snapshot][track-live]")
{
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->open("mixer.output"));
    live(fx, "track.volume", 3, 60.0f); // track 3's strip, with track 1 on the dock
    fx.settle();
    REQUIRE_FALSE(fx.shell->dirty(fx.now + 10));
    ++fx.values.liveChangesOf["send.amount"];
    CHECK_FALSE(fx.shell->dirty(fx.now + 10));
    for (const std::string_view key : {"track.volume", "track.pan"})
    {
        CAPTURE(key);
        ++fx.values.liveChangesOf[std::string(key)];
        CHECK(fx.shell->dirty(fx.now + 10));
        fx.settle();
    }
}

TEST_CASE("track live marks: TRACK MENU's MIXER dock", "[snapshot][track-live]")
{
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->open("track.menu"));
    fx.settle();
    int ticks = -1;
    // Walk the cards to MIXER: its dock binds VOLUME, PAN and SEND AMOUNT.
    for (int i = 0; i < 12 && ticks != 3; ++i)
    {
        live(fx, "track.volume", 1, 30.0f);
        live(fx, "track.pan", 1, 30.0f);
        live(fx, "send.amount", 1, 30.0f);
        fx.settle();
        ticks = dockTicks(fx);
        if (ticks == 3)
            break;
        hal::ControlEvent e;
        e.control = hal::Control::Selector;
        e.kind = hal::ControlEvent::Kind::Turn;
        e.value = 1;
        fx.shell->dispatch(e, fx.now);
    }
    CHECK(ticks == 3);
}
