// The breadcrumb and first key follow the body edge. The key's touch area is its face in every theme.
#include "snapshot/Fixture.h"

#include "gui/core/Layout.h"
#include "gui/core/Touch.h"
#include "gui/widgets/ContextBar.h"

#include <catch_amalgamated.hpp>

#include <cmath>
#include <string>

namespace
{
void tap(snapshot::ShellFixture& fx, float x, float y)
{
    hal::ControlEvent e;
    e.kind = hal::ControlEvent::Kind::Touch;
    e.control = hal::Control::Screen;
    e.x = static_cast<std::int16_t>(std::lround(x / gui::touch::kToCanvas));
    e.y = static_cast<std::int16_t>(std::lround(y / gui::touch::kToCanvas));
    for (const auto value : {gui::touch::kDown, gui::touch::kUp})
    {
        e.value = static_cast<std::int16_t>(value);
        fx.now += 10;
        fx.shell->dispatch(e, fx.now);
    }
    fx.settle();
}

constexpr float performanceTop = 31 * gui::touch::kToCanvas;
// Where the breadcrumb's first word and the first key's face start in the settled frame (-1: not found).
struct Edges
{
    float crumb = -1, key = -1;
};
Edges edges(const gui::DrawList& dl, float keyTop)
{
    Edges out;
    for (const auto& c : dl.commands())
    {
        if (c.op == gui::DrawCmd::Op::Text && out.crumb < 0 && dl.textOf(c) == "DRIFTMIX")
            out.crumb = c.rect.x;
        // The first key's face: the leftmost fill that starts on the keys' top and is as tall as a key.
        if (c.op == gui::DrawCmd::Op::Fill && c.rect.y == keyTop && c.rect.h > 60 && c.rect.w < 200 &&
            (out.key < 0 || c.rect.x < out.key))
            out.key = c.rect.x;
    }
    return out;
}
} // namespace

TEST_CASE("snapshot.header: the original four themes keep the same readout size at two- and three-digit tempos",
          "[snapshot][theme][header-size]")
{
    using gui::theme::Skin;
    snapshot::ShellFixture fx;
    for (const auto skin : {Skin::Classic, Skin::Dark, Skin::Light, Skin::DriftOS})
        for (const auto* tempo : {"90.0", "120.0"})
        {
            CAPTURE(static_cast<int>(skin), tempo);
            fx.shell->state().skin = skin;
            fx.shell->state().bpm.format("%s", tempo);
            const auto& dl = fx.settle();
            int found = 0;
            for (const auto& c : dl.commands())
                if (c.op == gui::DrawCmd::Op::Text && c.rect.y < gui::layout::slotA.bottom() && dl.textOf(c) == tempo)
                {
                    CHECK(gui::baseTextStyle(c.style) == gui::TextStyleId::Value);
                    ++found;
                }
            CHECK(found == 1);
        }
}

TEST_CASE("snapshot.header: BPM and CLOCK stay centred in equal columns for each source", "[snapshot][theme]")
{
    using gui::theme::Skin;
    snapshot::ShellFixture fx;
    auto& state = fx.shell->state();
    state.skin = GENERATE(Skin::Classic, Skin::DriftOS, Skin::Dark, Skin::Light, Skin::Noir, Skin::CloudPop);
    state.bpm.format("128.0");
    constexpr auto px = gui::touch::kToCanvas;
    for (const std::string_view badge : {"INT", "MIDI", "LINK", "AUDIO", "ABLETON LINK", "LOST"})
    {
        CAPTURE(badge);
        state.syncBadge = badge == "INT" ? "" : badge;
        state.syncLost = badge == "LOST";
        const auto& dl = fx.settle();
        const auto check = [&](std::string_view label, float x) {
            CAPTURE(label);
            for (const auto& c : dl.commands())
                if (c.op == gui::DrawCmd::Op::Text && c.rect.y > performanceTop && c.rect.y < 74 * px &&
                    c.rect.x > 88 * px && c.rect.x < 207 * px && dl.textOf(c) == label)
                {
                    CHECK(c.align == gui::Align::Centre);
                    CHECK(c.rect.x == Catch::Approx(x * px));
                    const bool caption = label == "BPM" || label == "CLOCK";
                    const float mid = caption ? 55 * px - 19 : 61 * px;
                    CHECK(c.rect.y == Catch::Approx(mid + gui::capMidAboveCentre(gui::baseTextStyle(c.style))));
                    CHECK(snapshot::measure(c.style, label) <= 59 * px);
                    return;
                }
            FAIL("Missing header text");
        };
        check("BPM", 117.5f);
        check("128.0", 117.5f);
        check("CLOCK", 177.5f);
        check(badge == "ABLETON LINK" ? "ABLETON" : badge, 177.5f);
    }
}

TEST_CASE("snapshot.header: every header starts at the body's left edge", "[snapshot]")
{
    using gui::theme::Skin;
    constexpr float keyMidY = 97;
    for (const auto skin : {Skin::Classic, Skin::DriftOS, Skin::Dark, Skin::Light, Skin::Noir})
    {
        CAPTURE(static_cast<int>(skin));
        for (const std::string_view stockPlaces : {"home", "trackSetting", "mixer"})
        {
            CAPTURE(stockPlaces);
            snapshot::ShellFixture fx;
            fx.shell->state().skin = skin;
            if (stockPlaces != "home")
                REQUIRE(fx.shell->open(stockPlaces));
            const bool performance = stockPlaces != "trackSetting";
            const auto e = edges(fx.settle(), performance ? performanceTop : gui::layout::ctlY);
            CHECK(e.crumb == (performance ? 16 : 29));
            CHECK(e.key == e.crumb);
            tap(fx, performance ? 14 : 20, keyMidY); // left of the key: nothing
            CHECK(fx.shell->current().id == (stockPlaces == "mixer" ? "home" : stockPlaces));
            tap(fx, 40, keyMidY); // PROJECT
            CHECK(fx.shell->current().id == "project");
        }
        for (const std::string_view atMargin : {"utility", "waves.four", "xyfx", "sceneManager"})
        {
            CAPTURE(atMargin);
            snapshot::ShellFixture fx;
            fx.shell->state().skin = skin;
            REQUIRE(fx.shell->open(atMargin));
            const auto e = edges(fx.settle(), atMargin == "sceneManager" ? gui::layout::ctlY : performanceTop);
            CHECK(e.crumb == gui::layout::breadcrumbX);
            CHECK(e.key == gui::layout::slotA.x);
            tap(fx, 20, keyMidY); // inside the key now: performance pages have BACK
            CHECK(fx.shell->current().id == (atMargin == "sceneManager" ? "project" : "home"));
        }
        // A track screen: the key is BACK and reaches the margin too.
        snapshot::ShellFixture fx;
        fx.shell->state().skin = skin;
        REQUIRE(fx.shell->open("track.menu"));
        REQUIRE(fx.shell->open("track.playback"));
        CHECK(edges(fx.settle(), 58).key == gui::layout::slotA.x);
        tap(fx, 20, keyMidY);
        CHECK(fx.shell->current().id == "track.menu");
    }
}

TEST_CASE("snapshot.header: the HOME and MIXER keys work on both press and release", "[snapshot][wide-mixer]")
{
    using gui::theme::Skin;
    snapshot::ShellFixture fx;
    fx.shell->state().skin = GENERATE(Skin::Classic, Skin::DriftOS, Skin::Light, Skin::Dark, Skin::Noir, Skin::CloudPop);
    for (const bool onRelease : {false, true})
    {
        fx.values.set("ui.touchRelease", 0, onRelease ? 1.0f : 0.0f);
        for (const std::string_view screen : {"home", "mixer"})
        {
            CAPTURE(onRelease, screen);
            fx.shell->home();
            if (screen != "home")
                REQUIRE(fx.shell->open(screen));
            CHECK(edges(fx.settle(), performanceTop).key == 16);
            tap(fx, 14, 97);
            CHECK(fx.shell->current().id == "home");
            tap(fx, 16, 97);
            CHECK(fx.shell->current().id == "project");
            tap(fx, 1098, 90); // SYNC I/O stays beside Utility across performance pages
            REQUIRE(fx.shell->current().id == "mixer.sync");
            tap(fx, 1098, 90);
            CHECK(fx.shell->current().id == "project");
        }
    }
}

TEST_CASE("snapshot.header: SYNC I/O returns to the same device chain and slot", "[snapshot]")
{
    snapshot::ShellFixture fx;
    fx.settle();
    tap(fx, 890, 600);
    REQUIRE(fx.shell->current().id == "mixer.busFx");
    const auto slot = fx.shell->state().rackSlot;
    REQUIRE(base::effectScope(slot) == base::FxScope::Master);
    tap(fx, 1098, 90);
    REQUIRE(fx.shell->current().id == "mixer.sync");
    tap(fx, 40, 90);
    CHECK(fx.shell->current().id == "mixer.busFx");
    CHECK(fx.shell->state().rackSlot == slot);
}

TEST_CASE("snapshot.header: the menu and preset touch regions follow their visible keys", "[snapshot][theme]")
{
    using Bar = gui::ContextBar;
    namespace L = gui::layout;
    Bar bar;
    CHECK(bar.hit(265, 97) == Bar::Bpm);
    CHECK(bar.hit(266, 97) == Bar::Quantize);
    CHECK(bar.hit(485, 97) == Bar::Scene);
    CHECK(bar.hit(486, 97) == Bar::Pattern);
    for (int i = 0; i < L::menuCount; ++i)
    {
        const auto r = L::menuButton(i);
        CHECK(bar.hit(r.x + 1, r.y + 1) == Bar::Menu0 + i);
        CHECK(bar.hit(r.right() - 1, r.bottom() - 1) == Bar::Menu0 + i);
        CHECK(bar.hit(r.right() + 1, 97) == Bar::None);
    }
    gui::ContextBarModel m;
    m.preset = true;
    m.presetKey = "REPLACE";
    bar.set(m);
    CHECK(bar.hit(269, 97) == Bar::Bpm);
    CHECK(bar.hit(270, 97) == Bar::Quantize);
    CHECK(bar.hit(L::slotE.x + 10, 97) == Bar::PresetCard);
    const auto centre = [&](gui::RectF r) { return bar.hit(r.x + r.w / 2, r.y + r.h / 2); };
    CHECK(centre(Bar::presetKeyRect()) == Bar::PresetKey);
    CHECK(centre(Bar::presetPrevRect()) == Bar::PresetPrev);
    CHECK(centre(Bar::presetNextRect()) == Bar::PresetNext);
}

TEST_CASE("snapshot.header: NOIR opens Scene from its left edge and keeps the gap inactive", "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = gui::theme::Skin::Noir;
    fx.values.set("ui.touchRelease", 0, GENERATE(0.0f, 1.0f));
    fx.settle();
    // The performance header has its own CLOCK hit area.
    tap(fx, 284, 97);
    REQUIRE(fx.shell->current().id == "mixer.sync");
    fx.shell->back();
    REQUIRE(fx.shell->current().id == "home");
    REQUIRE(fx.shell->open("trackSetting"));
    fx.settle();
    // NOIR's menu tempo ends at 362 and Scene starts at 372. The other themes start Scene at 390.
    tap(fx, 367, 97);
    REQUIRE(fx.shell->current().id == "trackSetting");
    tap(fx, 375, 97);
    CHECK(fx.shell->current().id == "sceneManager");
}

TEST_CASE("snapshot.header: the tempo and swing steppers respond at their drawn marks in every theme",
          "[snapshot][theme]")
{
    using gui::theme::Skin;
    snapshot::ShellFixture fx;
    fx.shell->state().skin = GENERATE(Skin::Classic, Skin::DriftOS, Skin::Light, Skin::Dark, Skin::Noir, Skin::CloudPop);
    REQUIRE(fx.shell->open("bpmQuantize"));
    const auto tapMark = [&](std::string_view mark)
    {
        const auto& dl = fx.settle();
        for (const auto& c : dl.commands())
            if (c.op == gui::DrawCmd::Op::Text && dl.textOf(c) == mark)
            {
                tap(fx, c.rect.x, c.rect.y);
                return;
            }
        FAIL("missing stepper mark " << mark);
    };
    const auto checkSteps = [&](std::string_view key)
    {
        const auto before = fx.values.get(key, 0);
        tapMark("+");
        CHECK(fx.values.get(key, 0) > before);
        tapMark("−");
        CHECK(fx.values.get(key, 0) == before);
    };
    checkSteps("project.tempo");
    tap(fx, 900, 244); // focus SWING
    checkSteps("project.swing");
}
