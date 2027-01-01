// The THEME skins on whole frames (gui/theme/Skin.h, resources/design/app-tokens.json): UTILITY › DISPLAY › THEME
// offers them (DRIFTOS, SP-16 CLASSIC) and the frame follows at once; HOME or the pads, a TRACK MENU and a popup are
// drawn with the skin's tokens, its geometry and its artwork. The checks read the frame's commands (which colour,
// where, which image) and, for the artwork, the rendered pixels at the unit's 800 × 480.
#include "snapshot/Fixture.h"

#include "gui/core/Layout.h"
#include "gui/core/Touch.h"
#include "gui/render/GlesRenderer.h"
#include "gui/screens/mixer/MutedDeck.h"
#include "gui/screens/trackmenu/DeckView.h"
#include "gui/screens/utility/SettingsList.h"
#include "gui/theme/CloudPop.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/DeckTransport.h"
#include "gui/widgets/EnvelopeEditor.h"
#include "unit/gui/FakeGles.h"
#include "unit/gui/RenderFixtures.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using Kind = hal::ControlEvent::Kind;
using gui::DrawCmd;
using gui::theme::Skin;
namespace L = gui::layout;

// Expected panel geometry in the 800 by 480 image. Each deck has one setting tile.
gui::RectF settingTile(int deck)
{
    const float x = 18 + 176 * static_cast<float>(deck - 1);
    constexpr auto px = gui::touch::kToCanvas;
    return {x * px, 210 * px, (x + 171) * px - x * px, 70 * px};
}

gui::RectF deckCard(int deck)
{
    constexpr float px = gui::touch::kToCanvas;
    constexpr float left[] = {10, 206, 403, 599};
    const float x = left[deck - 1];
    return {x * px, 91 * px, (x + 191) * px - x * px, 348 * px - 91 * px};
}

void send(snapshot::ShellFixture& fx, Kind kind, hal::Control c, int value = 0)
{
    hal::ControlEvent e;
    e.kind = kind;
    e.control = c;
    e.value = static_cast<std::int16_t>(value);
    fx.shell->dispatch(e, fx.now);
    fx.settle();
}
void push(snapshot::ShellFixture& fx)
{
    send(fx, Kind::Press, hal::Control::SelectorPush);
    send(fx, Kind::Release, hal::Control::SelectorPush);
}

bool same(const gui::RectF& a, const gui::RectF& b)
{
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}
bool hasFill(const gui::DrawList& dl, gui::RectF r, std::uint32_t argb)
{
    const auto c = dl.commands();
    return std::any_of(c.begin(), c.end(), [&](const DrawCmd& d)
                       { return d.op == DrawCmd::Op::Fill && d.argb == argb && same(d.rect, r); });
}
bool hasFillColour(const gui::DrawList& dl, std::uint32_t argb)
{
    const auto c = dl.commands();
    return std::any_of(c.begin(), c.end(),
                       [&](const DrawCmd& d) { return d.op == DrawCmd::Op::Fill && d.argb == argb; });
}
// The image drawn into `r` (null when none is).
const gui::Image* imageAt(const gui::DrawList& dl, gui::RectF r)
{
    for (const auto& d : dl.commands())
        if (d.op == DrawCmd::Op::Image && same(d.rect, r))
            return d.image;
    return nullptr;
}
int images(const gui::DrawList& dl)
{
    const auto c = dl.commands();
    return static_cast<int>(
        std::count_if(c.begin(), c.end(), [](const DrawCmd& d) { return d.op == DrawCmd::Op::Image; }));
}
const DrawCmd* textCmd(const gui::DrawList& dl, std::string_view text)
{
    for (const auto& d : dl.commands())
        if (d.op == DrawCmd::Op::Text && dl.textOf(d) == text)
            return &d;
    return nullptr;
}
bool hasRoundedFace(const gui::DrawList& dl, gui::RectF r, float radius)
{
    return std::any_of(dl.commands().begin(), dl.commands().end(), [&](const DrawCmd& c)
                       { return c.op == DrawCmd::Op::Fill && same(c.rect, r) && c.radius == radius; });
}
} // namespace

TEST_CASE("snapshot.theme: Cloud Pop brightens selected keys and playback without recolouring muted decks",
          "[snapshot][theme]")
{
    constexpr gui::RectF key {40, 100, 144, 80};
    gui::FocusState focus {};
    const gui::TextMeasure measure = &snapshot::measure;
    gui::DrawList dl;
    for (const float opacity : {1.0f, 0.5f})
    {
        CAPTURE(opacity);
        const auto p = gui::theme::faded(gui::tokens::cloudPop, opacity);
        const gui::UiContext ctx {p, measure, 0, focus};
        const auto blue = gui::theme::withOpacity(0xff0074b8u, opacity);
        const auto green = gui::theme::withOpacity(0xff008536u, opacity);
        dl.clear();
        gui::Button::draw(dl, ctx, key, {"SYNC", gui::ButtonStyle::Primary});
        CHECK(hasFill(dl, key, blue));
        REQUIRE(textCmd(dl, "SYNC"));
        CHECK(textCmd(dl, "SYNC")->argb == p.onAccent);
        dl.clear();
        gui::deckTransport(dl, ctx, key, true, true);
        CHECK(hasFill(dl, key, green));
        CHECK(hasFillColour(dl, p.onAccent));
        dl.clear();
        gui::deckTransport(dl, ctx, key, true, false);
        CHECK_FALSE(hasFill(dl, key, green));
        CHECK(hasFillColour(dl, green));
        const auto muted = gui::screens::mutedDeckPalette(p);
        const gui::UiContext quiet {muted, measure, 0, focus};
        dl.clear();
        gui::Button::draw(dl, quiet, key, {"SYNC", gui::ButtonStyle::Primary});
        CHECK(hasFill(dl, key, muted.accent));
        dl.clear();
        gui::deckTransport(dl, quiet, key, true, true);
        CHECK(hasFill(dl, key, muted.play));
    }
}

TEST_CASE("snapshot.theme: a fresh start is SP-16 CLASSIC; a saved THEME is kept", "[snapshot][theme]")
{
    {
        snapshot::ShellFixture fx(false); // nothing saved: the setting's default
        CHECK(fx.values.get("ui.theme", 0) == 3);
        CHECK(fx.shell->state().skin == Skin::Classic);
        const auto& dl = fx.settle();
        REQUIRE_FALSE(dl.commands().empty());
        CHECK(dl.commands()[0].argb == gui::tokens::classic.bg);
        CHECK(imageAt(dl, L::canvas) == nullptr);
    }
    for (const auto& [saved, skin] :
         {std::pair {0.0f, Skin::Dark}, std::pair {1.0f, Skin::Light}, std::pair {2.0f, Skin::DriftOS},
          std::pair {4.0f, Skin::Noir}, std::pair {5.0f, Skin::CloudPop}})
    {
        snapshot::ShellFixture fx(false);
        fx.values.set("ui.theme", 0, saved);
        // A shell made over these values (the app's start): the saved choice, not the default.
        gui::ShellConfig cfg;
        cfg.screens = &fx.screens;
        cfg.bodies = &fx.bodies;
        cfg.popups = &fx.popups;
        cfg.values = &fx.values;
        cfg.measure = &snapshot::measure;
        gui::Shell shell(std::move(cfg));
        CHECK(shell.state().skin == skin);
    }
    // UTILITY › DISPLAY › THEME shows the default.
    gui::screens::utility::forgetUtilityFocus();
    snapshot::ShellFixture fx(false);
    REQUIRE(fx.shell->open("utility.display"));
    CHECK(textCmd(fx.settle(), "SP-16 CLASSIC") != nullptr);
}

TEST_CASE("snapshot.theme: CLOUD POP follows the selector and keeps the four-deck console", "[snapshot][theme]")
{
    gui::screens::utility::forgetUtilityFocus();
    snapshot::ShellFixture fx(false);
    REQUIRE(fx.shell->open("utility.display"));
    fx.settle();
    push(fx);
    send(fx, Kind::Turn, hal::Control::Selector, 2);
    REQUIRE(fx.shell->state().skin == Skin::CloudPop);
    push(fx);
    CHECK(fx.values.get("ui.theme", 0) == 5);
    CHECK(textCmd(fx.settle(), "CLOUD POP") != nullptr);
    fx.shell->back();
    REQUIRE(fx.shell->current().id == "home");
    const auto& home = fx.settle();
    const auto* sky = imageAt(home, L::canvas);
    REQUIRE(sky != nullptr);
    CHECK(sky->width == 800);
    CHECK(sky->height == 480);
    for (const auto* label : {"SEQ", "EXT", "BPM", "CLOCK", "DECK 1"})
    {
        CAPTURE(label);
        const auto* c = textCmd(home, label);
        REQUIRE(c != nullptr);
        CHECK(c->style >= gui::TextStyleId::CloudPopCaption);
    }
    CHECK(imageAt(fx.settle(), L::canvas) == sky);
    // Both ways to enter the same console omit the editor sheet.
    CHECK(imageAt(home, gui::theme::cloud::sheet) == nullptr);
    REQUIRE(fx.shell->open("mixer"));
    CHECK(imageAt(fx.settle(), gui::theme::cloud::sheet) == nullptr);
    REQUIRE(fx.shell->open("utility.display"));
    CHECK(imageAt(fx.settle(), gui::theme::cloud::sheet) != nullptr);
}

TEST_CASE("snapshot.theme: NOIR follows the selector and reverses only the selected setting tile", "[snapshot][theme]")
{
    gui::screens::utility::forgetUtilityFocus();
    snapshot::ShellFixture fx(false);
    REQUIRE(fx.shell->open("utility.display"));
    fx.settle();
    push(fx);
    send(fx, Kind::Turn, hal::Control::Selector, 1); // SP-16 CLASSIC to NOIR
    REQUIRE(fx.shell->state().skin == Skin::Noir);
    push(fx);
    CHECK(fx.values.get("ui.theme", 0) == 4);
    CHECK(textCmd(fx.settle(), "NOIR") != nullptr);

    fx.shell->back();
    REQUIRE(fx.shell->current().id == "home");
    const auto& p = gui::tokens::noir;
    fx.shell->selectTrack(1);
    const auto& dl = fx.settle();
    CHECK(images(dl) == 0);
    CHECK(hasFill(dl, L::statusRow, p.text1));
    REQUIRE(fx.shell->open("trackSetting"));
    const auto& settings = fx.settle();
    const auto pad = settingTile(1);
    CHECK(hasFill(settings, pad, p.text1));
    CHECK(hasFill(settings, settingTile(2), p.surface2));
    const auto* kick = textCmd(settings, "Kick_01");
    REQUIRE(kick);
    CHECK(kick->style == gui::TextStyleId::NoirTitle);
    CHECK(kick->argb == p.bg);
    const auto* tempo = textCmd(settings, "BPM");
    REQUIRE(tempo);
    CHECK(tempo->style == gui::TextStyleId::NoirLabel);

    send(fx, Kind::Turn, hal::Control::Selector, -1);
    REQUIRE(fx.shell->state().selectedTrack == base::kDecks);
    fx.values.set("track.colour", fx.shell->state().trackScope(base::kDecks), 2);
    const auto& next = fx.settle();
    CHECK(hasFill(next, settingTile(base::kDecks), p.text1));
    CHECK(hasFill(next, pad, p.surface2));
    kick = textCmd(next, "Kick_01");
    REQUIRE(kick);
    CHECK(kick->argb == p.text1);
    CHECK(hasFillColour(next, gui::theme::trackColour(3)));
    CHECK_FALSE(hasFillColour(next, gui::theme::trackColour(1)));
}

TEST_CASE("snapshot.theme: the top four keys show each player's current transport", "[snapshot][theme]")
{
    gui::screens::DeckOverview decks;
    snapshot::ShellFixture fx;
    fx.views[std::string(gui::screens::kDeckOverview)] = &decks;
    const auto skin = GENERATE(Skin::Classic, Skin::DriftOS, Skin::Dark, Skin::Light, Skin::Noir, Skin::CloudPop);
    fx.shell->state().skin = skin;
    const auto& p = gui::theme::palette(skin);
    using State = gui::screens::DeckView::State;
    decks[0].state = decks[1].state = decks[2].state = State::Ready;
    decks[0].playing = true;
    decks[2].waiting = true;

    // Only look inside the space to the right of each number, in native display pixels.
    const auto check = [](const gui::DrawList& dl, int key, int triangles, int bars, std::uint32_t colour) {
        CAPTURE(key);
        constexpr auto px = gui::touch::kToCanvas;
        const float right = (388 + 88 * (key - 1)) * px;
        int play = 0, pause = 0;
        for (const auto& c : dl.commands())
        {
            if (c.rect.x < right - 25 * px || c.rect.x >= right || c.rect.y < 43 * px || c.rect.y > 69 * px)
                continue;
            if (c.op == DrawCmd::Op::Fills)
            {
                const auto columns = dl.barsOf(c);
                REQUIRE(columns.size() == 12);
                CHECK(std::ranges::all_of(columns, [&](const auto& col) { return col.argb == colour; }));
                CHECK(c.rect.w == Catch::Approx(12 * px));
                CHECK(c.rect.right() == Catch::Approx(right - 12 * px));
                ++play;
            }
            else if (c.op == DrawCmd::Op::Fill)
            {
                CHECK(c.rect.w == 6);
                CHECK(c.rect.h == 22);
                CHECK(c.rect.x == Catch::Approx(right - 18 * px + (pause ? 3 : -9)));
                CHECK(c.argb == colour);
                ++pause;
            }
        }
        CHECK(play == triangles);
        CHECK(pause == bars);
    };

    // Classic dims secondary text on HOME only. Other performance pages use the normal palette.
    const auto secondary = skin == Skin::Classic ? p.text3 : p.text2;
    const auto& first = fx.settle();
    check(first, 1, 1, 0, skin == Skin::CloudPop ? 0xff008536u : p.play);
    check(first, 2, 0, 2, secondary);
    check(first, 3, 1, 0, p.warn);
    check(first, 4, 0, 0, 0);
    decks[0].playing = false;
    decks[1].playing = decks[1].cueing = true;
    decks[2].waiting = false;
    decks[2].playing = true;
    decks[3].state = State::Ready;
    fx.shell->state().tracks[2].muted = fx.shell->state().tracks[3].muted = true;
    const auto& next = fx.settle();
    check(next, 1, 0, 2, secondary);
    check(next, 2, 1, 0, p.warn);
    check(next, 3, 1, 0, secondary);
    check(next, 4, 0, 2, p.text3);
    REQUIRE(fx.shell->open("waves.four"));
    const auto& waves = fx.settle();
    check(waves, 1, 0, 2, p.text2);
    check(waves, 2, 1, 0, p.warn);
    check(waves, 3, 1, 0, p.text2);
    check(waves, 4, 0, 2, p.text3);
}

TEST_CASE("snapshot.theme: mute greys just the affected channel and releases the original artwork", "[snapshot][theme]")
{
    gui::screens::DeckOverview decks;
    snapshot::ShellFixture fx;
    fx.views[std::string(gui::screens::kDeckOverview)] = &decks;
    fx.shell->state().skin = GENERATE(Skin::Classic, Skin::DriftOS, Skin::Dark, Skin::Light, Skin::Noir, Skin::CloudPop);
    fx.shell->selectTrack(1);
    base::SongInfo song;
    song.title = "Sunrise";
    song.pixels.assign(base::SongInfo::kSize * base::SongInfo::kSize, 0xff22bb66u);
    // The same song on two players must keep its colour on the other one.
    decks[0].song = decks[1].song = std::make_shared<gui::SongCard>(std::move(song));
    decks[0].state = decks[1].state = gui::screens::DeckView::State::Ready;
    decks[0].playing = decks[1].playing = true;
    for (const auto screen : {"home", "waves.four", "waves.two"})
    {
        CAPTURE(screen);
        REQUIRE(fx.shell->open(screen));
        const auto& colour = decks[0].song->cover;
        for (bool mute : {false, true, true, false})
        {
            CAPTURE(mute);
            fx.shell->state().tracks[0].muted = mute;
            const auto& dl = fx.settle();
            CHECK((textCmd(dl, "MUTED") != nullptr) == mute);
            int count = 0;
            for (const auto& c : dl.commands())
            {
                if (c.op != DrawCmd::Op::Image || c.image->width != base::SongInfo::kSize)
                    continue;
                REQUIRE(c.image->pixels);
                if (mute && count == 0)
                {
                    CHECK(c.image != &colour);
                    const auto pixel = c.image->pixels[0];
                    CHECK((pixel >> 16 & 255u) == (pixel >> 8 & 255u));
                    CHECK((pixel >> 8 & 255u) == (pixel & 255u));
                    CHECK((c.argb >> 24) < 255);
                }
                else
                    CHECK(c.image == &colour);
                ++count;
            }
            CHECK(count == 2);
            CHECK(colour.pixels[0] == 0xff22bb66u);
        }
    }
}

TEST_CASE("snapshot.theme: NOIR deck meters follow both channels on selected and unselected decks", "[snapshot][theme]")
{
    for (const int selected : {1, 2})
        for (const float peak : {0.0f, 0.1f, 1.0f})
        {
            CAPTURE(selected, peak);
            snapshot::ShellFixture fx;
            fx.shell->state().skin = Skin::Noir;
            fx.shell->selectTrack(selected);
            gui::MeterSnapshot meters;
            meters.trackPeak[0] = {peak, peak / 2};
            fx.shell->feeds().supply(meters, {});
            const auto& dl = fx.settle();
            for (const int ch : {0, 1})
            {
                const float x = deckCard(1).x + 69 + 10 * ch;
                const auto& p = gui::tokens::noir;
                constexpr float top = 91 * gui::touch::kToCanvas + 72 + 47 - 40 + 2 * gui::touch::kToCanvas;
                constexpr float bottom = 348 * gui::touch::kToCanvas - 2 * gui::touch::kToCanvas;
                REQUIRE(hasFill(dl, {x, top, 7, bottom - top}, p.surface2));
                const auto db = fx.shell->feeds().track(1).db[ch];
                int lit = 0;
                for (const auto& c : dl.commands())
                    if (c.op == DrawCmd::Op::Fill && c.rect.x == x && c.rect.w == 7 && c.argb != p.surface2)
                    {
                        CHECK(c.rect.bottom() == Catch::Approx(bottom));
                        CHECK(c.rect.h == Catch::Approx((db + 54) * (bottom - top) / 60));
                        CHECK(c.argb == (db >= 0 ? p.warn : gui::theme::trackColour(p, 1, false)));
                        ++lit;
                    }
                CHECK(lit == (peak > 0 ? 1 : 0));
            }
        }
}

TEST_CASE("snapshot.theme: THEME offers DRIFTOS, and the frame follows at once", "[snapshot][theme]")
{
    gui::screens::utility::forgetUtilityFocus();
    snapshot::ShellFixture fx; // a saved DARK
    REQUIRE(fx.shell->open("utility.display"));
    fx.settle();
    snapshot::TableSource values;
    const auto labels = gui::screens::utility::rowLabels("utility.display", values, nullptr);
    REQUIRE_FALSE(labels.empty());
    REQUIRE(labels.front() == "THEME"); // the first row: the list's focus on entry
    REQUIRE(fx.shell->state().skin == Skin::Dark);
    CHECK(images(fx.dl) == 0);

    push(fx);                                        // edit THEME
    send(fx, Kind::Turn, hal::Control::Selector, 2); // DARK → LIGHT → DRIFTOS, live
    CHECK(fx.shell->state().skin == Skin::DriftOS);
    push(fx); // commit
    CHECK(fx.values.get("ui.theme", 0) == 2);
    REQUIRE(fx.shell->state().skin == Skin::DriftOS);
    const auto& dl = fx.settle();
    REQUIRE(textCmd(dl, "DRIFTOS") != nullptr); // the row shows the choice
    const auto cmds = dl.commands();
    REQUIRE(cmds.size() > 2);
    CHECK(cmds[0].op == DrawCmd::Op::Fill);
    CHECK(cmds[0].argb == gui::tokens::driftos.bg);
    // The backdrop straight after the background: the whole canvas, one 800 × 480 picture.
    REQUIRE(cmds[1].op == DrawCmd::Op::Image);
    CHECK(same(cmds[1].rect, L::canvas));
    REQUIRE(cmds[1].image != nullptr);
    CHECK(cmds[1].image->width == 800);
    CHECK(cmds[1].image->height == 480);
    constexpr float px = gui::touch::kToCanvas;
    CHECK(hasRoundedFace(dl, {10 * px, 31 * px, 85 * px - 10 * px, 83 * px - 31 * px}, gui::tokens::radiusM));

    push(fx);
    send(fx, Kind::Turn, hal::Control::Selector, -2); // back to DARK
    push(fx);
    CHECK(fx.values.get("ui.theme", 0) == 0);
    CHECK(fx.shell->state().skin == Skin::Dark);
    CHECK(images(fx.settle()) == 0);
}

TEST_CASE("snapshot.theme: DRIFTOS draws HOME and TRACK SETTING over the backdrop",
          "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::DriftOS;
    fx.shell->selectTrack(1);
    const auto& home = fx.settle();
    REQUIRE(fx.shell->current().id == "home");
    const auto& p = gui::tokens::driftos;
    REQUIRE(imageAt(home, L::canvas) != nullptr);
    CHECK(hasFill(home, deckCard(1), p.surface1));
    CHECK(hasFill(home, deckCard(base::kDecks), p.surface1));

    REQUIRE(fx.shell->open("trackSetting"));
    const auto& dl = fx.settle();
    const auto* flare = imageAt(dl, L::canvas);
    REQUIRE(flare != nullptr);
    // Only a loaded pad has a solid number plate. Empty pads let the backdrop through.
    const auto pad = settingTile(1);
    const auto empty = settingTile(4);
    CHECK(hasFill(dl, pad, p.surface2));
    CHECK(hasFill(dl, empty, gui::theme::withOpacity(p.surface1, 0.76f)));
    CHECK(hasFill(dl, {pad.x + 16, pad.y + 12, 32, 28}, gui::theme::trackColour(p, 1)));
    CHECK(gui::theme::trackColour(p, 1) == 0xFFFF8B7Fu);
    const gui::RectF outline{empty.x + 16, empty.y + 12, 32, 28};
    const auto cmds = dl.commands();
    CHECK(std::any_of(cmds.begin(), cmds.end(), [&](const DrawCmd& d)
                      { return d.op == DrawCmd::Op::Stroke && same(d.rect, outline); }));
    CHECK_FALSE(hasRoundedFace(dl, outline, gui::tokens::radiusS));
    // The selected pad carries the selection print at native panel resolution.
    const auto* print = imageAt(dl, {pad.x + 3.2f, pad.y + 3.2f, pad.w - 6.4f, pad.h - 6.4f});
    REQUIRE(print != nullptr);
    CHECK(print->width == 167);
    CHECK(print->height == 66);
    // The knob strip's wash: one 800 × 75 image over the whole strip.
    const auto* wash = imageAt(dl, L::knobStrip);
    REQUIRE(wash != nullptr);
    CHECK(wash->width == 800);
    CHECK(wash->height == 75);
    // The Classic header: PROJECT's key in the stock display's place.
    CHECK(hasFill(dl, {29, 58, 113, 78}, p.surface2));
    CHECK(hasRoundedFace(dl, {29, 58, 113, 78}, gui::tokens::radiusM));
    CHECK(hasRoundedFace(dl, pad, gui::tokens::radiusM));
    CHECK(hasRoundedFace(dl, empty, gui::tokens::radiusM));

    // On the unit's 800 × 480 the gap between two pads shows the backdrop's own pixel, the wash its own.
    const auto image = snapshot::render(dl, 800, 480);
    const auto at = [&](const gui::Image& img, int x, int y)
    { return img.pixels[static_cast<std::size_t>(y) * img.stride + static_cast<std::size_t>(x)] & 0x00FFFFFFu; };
    const int gx = 543, gy = 240; // between pads 3 and 4
    CHECK(image.px[static_cast<std::size_t>(gy * 800 + gx)] == at(*flare, gx, gy));
    CHECK(at(*flare, gx, gy) != (p.bg & 0x00FFFFFFu));
    const int wy = 470, wx = 400; // in the strip, clear of its readouts' text
    CHECK(image.px[static_cast<std::size_t>(wy * 800 + wx)] == at(*wash, wx, wy - 405));
}

TEST_CASE("snapshot.theme: DRIFTOS keeps deck and setting names inside their own panels", "[snapshot][theme]")
{
    gui::screens::DeckOverview decks;
    snapshot::ShellFixture fx;
    fx.views[std::string(gui::screens::kDeckOverview)] = &decks;
    fx.shell->state().skin = Skin::DriftOS;
    for (int t = 1; t <= base::kDecks; ++t)
    {
        const auto i = static_cast<std::size_t>(t - 1);
        decks[i].name = fx.shell->state().tracks[i].name;
    }
    for (const auto id : {"home", "trackSetting"})
    {
        REQUIRE(fx.shell->open(id));
        const bool home = fx.shell->current().id == "home";
        const auto& dl = fx.settle();
        for (int deck = 1; deck <= 3; ++deck)
        {
            const auto r = home ? deckCard(deck) : settingTile(deck);
            const auto* name = textCmd(dl, decks[deck - 1].name);
            REQUIRE(name != nullptr);
            CHECK(name->style == (home ? gui::TextStyleId::DeckTitle : gui::TextStyleId::Value));
            REQUIRE(name->textClip.active());
            CHECK(name->textClip.left > r.x);
            CHECK(name->textClip.right < r.right());
        }
    }
}

TEST_CASE("snapshot.theme: DRIFTOS draws the TRACK MENU in the track's ink on the backdrop", "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::DriftOS;
    REQUIRE(fx.shell->open("track.menu"));
    const auto& dl = fx.settle();
    REQUIRE(fx.shell->current().id == "track.menu");
    const auto& p = gui::tokens::driftos;
    CHECK(imageAt(dl, L::canvas) != nullptr);
    const gui::RectF frame {16, 152, 1248, 472};
    CHECK(hasFill(dl, frame, p.bg));
    const auto cmds = dl.commands();
    CHECK(std::any_of(cmds.begin(), cmds.end(),
                      [&](const DrawCmd& d)
                      {
                          return d.op == DrawCmd::Op::Stroke && same(d.rect, frame) &&
                                 d.argb == gui::theme::trackColour(p, 1) && d.radius == gui::tokens::radiusL;
                      }));
    CHECK(imageAt(dl, L::knobStrip) != nullptr);
    // The focused module card is printed with the selection ink: an image inside the frame other than the strip's.
    CHECK(std::any_of(cmds.begin(), cmds.end(),
                      [&](const DrawCmd& d)
                      {
                          return d.op == DrawCmd::Op::Image && d.rect.y >= frame.y &&
                                 d.rect.bottom() <= frame.bottom() && d.image != nullptr && d.image->stride == 800 &&
                                 d.image->height < 160;
                      }));
    CHECK(hasRoundedFace(dl, frame, gui::tokens::radiusL));
}

// What DRIFTOS's frames hand a GLES2 driver (the stub of unit/gui/FakeGles.h): its art (the flare, the knob wash, the
// selection prints) is persistent and goes up once; a later full redraw (a meter moving while playing redraws HOME
// whole) uploads none of it, only images that are not theme art, if any.
TEST_CASE("snapshot.theme: DRIFTOS's art goes to the GPU once, not on every redraw", "[snapshot][theme][gles-uploads]")
{
    const std::string screen = GENERATE("home", "track.menu");
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::DriftOS;
    fx.shell->selectTrack(1);
    if (screen != "home")
        REQUIRE(fx.shell->open(screen));
    const auto& dl = fx.settle();
    REQUIRE(fx.shell->current().id == screen);
    std::set<const std::uint32_t*> art;
    std::size_t artBytes = 0, otherBytes = 0;
    int otherImages = 0;
    for (const auto& c : dl.commands())
        if (c.op == DrawCmd::Op::Image && c.image != nullptr)
        {
            const std::size_t bytes = std::size_t {c.image->width} * c.image->height * 4;
            if (! c.image->persistent)
            {
                ++otherImages;
                otherBytes += bytes;
            }
            else if (art.insert(c.image->pixels).second)
                artBytes += bytes;
        }
    INFO(screen << ": " << art.size() << " art images, " << artBytes << " bytes; " << otherImages
                << " other image draws, " << otherBytes << " bytes");
    REQUIRE(art.size() >= 2); // the flare and the wash at least
    REQUIRE(art.size() <= 8); // every one keeps its texture
    CHECK(imageAt(dl, L::canvas)->persistent);
    const gui::RectF columns{0, L::columnTop, L::canvasW, L::columnH};
    const auto* wash = imageAt(dl, screen == "home" ? columns : L::knobStrip);
    REQUIRE(wash != nullptr);
    CHECK(wash->persistent);

    fakegles::Surface surface({800, 480});
    std::string error;
    auto gles = gui::makeGlesRenderer(surface, rendertest::atlas(0.625f), error);
    INFO(error);
    REQUIRE(gles);
    gui::FrameTiming first, again;
    fakegles::record().reset();
    REQUIRE(gles->render(dl, first));
    CHECK(first.textureBytes >= artBytes);
    CHECK(first.textureBytes <= artBytes + otherBytes);
    gles->invalidate();
    fakegles::record().reset();
    REQUIRE(gles->render(dl, again));
    INFO("first frame " << first.textureBytes << " bytes, " << first.textureAllocs << " allocations; full redraw "
                        << again.textureBytes << " bytes, " << again.textureAllocs << " allocations");
    CHECK(again.textureBytes <= otherBytes);
    CHECK(again.textureAllocs <= otherImages);
    CHECK(fakegles::record().texturesMade == 0);
    if (otherImages == 0)
        CHECK(again.textureBytes == 0);
}

TEST_CASE("snapshot.theme: DRIFTOS draws a modal popup with its title band and rounded rim over its scrim",
          "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::DriftOS;
    REQUIRE(fx.shell->open("bpmQuantize"));
    const auto& dl = fx.settle();
    const auto& p = gui::tokens::driftos;
    CHECK(hasFill(dl, L::canvas, p.overlay));      // the scrim in the DRIFTOS overlay
    CHECK(hasFill(dl, L::modalPanel, p.surface1)); // the body
    CHECK(hasFill(dl, {L::modalPanel.x, L::modalPanel.y, L::modalPanel.w, L::modalTitleH}, p.surface3));
    const auto* title = textCmd(dl, "BPM/QUANTIZE");
    REQUIRE(title != nullptr);
    CHECK(title->style == gui::TextStyleId::Value); // the Modal's own title, left (no centred repaint)
    CHECK(title->align == gui::Align::Left);
    CHECK(title->argb == p.text1);
    const auto* tap = textCmd(dl, "TAP");
    REQUIRE(tap != nullptr);
    CHECK(tap->style == gui::TextStyleId::ValueL); // TAP's own large key
    CHECK(hasRoundedFace(dl, L::modalPanel, gui::tokens::radiusL));
}

TEST_CASE("snapshot.theme: LIGHT uses a white TAP key between flashes", "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::Light;
    REQUIRE(fx.shell->open("bpmQuantize"));
    const auto& p = gui::tokens::lightContrast;
    constexpr gui::RectF key{120, 164, 336, 160};
    CHECK(hasFill(fx.settle(), key, p.surface2));
    hal::ControlEvent tap;
    tap.kind = Kind::Press;
    tap.control = hal::Control::ExtTap;
    fx.shell->dispatch(tap, fx.now);
    fx.dl.clear();
    fx.shell->frame(fx.dl, fx.now + 10);
    CHECK(hasFill(fx.dl, key, p.accent));
    CHECK(hasFill(fx.settle(), key, p.surface2));
    fx.shell->state().syncBadge = "MIDI";
    CHECK(hasFill(fx.settle(), key, p.surface1));
}

TEST_CASE("snapshot.theme: THEME offers SP-16 CLASSIC, and the frame follows at once", "[snapshot][theme]")
{
    gui::screens::utility::forgetUtilityFocus();
    snapshot::ShellFixture fx; // a saved DARK
    REQUIRE(fx.shell->open("utility.display"));
    fx.settle();
    push(fx);
    send(fx, Kind::Turn, hal::Control::Selector, 3); // DARK → LIGHT → DRIFTOS → SP-16 CLASSIC
    push(fx);
    CHECK(fx.values.get("ui.theme", 0) == 3);
    REQUIRE(fx.shell->state().skin == Skin::Classic);
    const auto& dl = fx.settle();
    const auto* themeName = textCmd(dl, "SP-16 CLASSIC");
    REQUIRE(themeName != nullptr);
    CHECK(themeName->align == gui::Align::Left);
    CHECK(themeName->style == gui::classicTextStyle(themeName->style));
    REQUIRE_FALSE(dl.commands().empty());
    CHECK(dl.commands()[0].argb == gui::tokens::classic.bg);
    CHECK(images(dl) == 0); // no artwork: the stock display's flat surfaces
    CHECK(hasFill(dl, L::statusRow, gui::tokens::classic.surface1));
}

TEST_CASE("snapshot.theme: HOME and TRACK SETTING use one balanced row of four decks in each theme",
          "[snapshot][theme]")
{
    for (const auto skin : {Skin::Dark, Skin::Light, Skin::DriftOS, Skin::Classic, Skin::Noir, Skin::CloudPop})
    {
        CAPTURE(static_cast<int>(skin));
        snapshot::ShellFixture fx;
        fx.shell->state().skin = skin;
        const auto& p = gui::theme::palette(skin);
        const auto& home = fx.settle();
        for (int t = 1; t <= base::kDecks; ++t)
        {
            const auto card = deckCard(t);
            if (p.cloudPop) // All four glass panels share one image. Each still has its own LOAD key.
            {
                const auto cmds = home.commands();
                CHECK(std::any_of(cmds.begin(), cmds.end(), [&](const auto& key) {
                    return key.op == DrawCmd::Op::Text && home.textOf(key) == "LOAD" &&
                           key.rect.x > card.x && key.rect.x < card.right() &&
                           key.rect.y > card.y && key.rect.y < card.y + 72;
                }));
            }
            else
                CHECK(hasFill(home, card, p.surface1));
        }
        REQUIRE(fx.shell->open("trackSetting"));
        const auto& dl = fx.settle();
        const auto body = L::bodyRects(gui::BodyTemplate::ContentMeter).content;
        for (int t = 1; t <= base::kDecks; ++t)
        {
            CAPTURE(t);
            const auto r = settingTile(t);
            const auto& summary = fx.shell->state().tracks[t - 1];
            const auto fill = p.noir && t == 1 ? p.text1 :
                              p.cloudPop ? gui::theme::withOpacity(p.surface1, 0.46f) :
                              p.driftos && ! summary.hasContent ? gui::theme::withOpacity(p.surface1, 0.76f) :
                              p.surface2;
            CHECK(hasFill(dl, r, fill));
            CHECK(r.y - body.y == Catch::Approx(body.bottom() - r.bottom()));
            CHECK(r.x - body.x == Catch::Approx(body.right() - settingTile(base::kDecks + 1 - t).right()));
        }
    }
}

TEST_CASE("snapshot.theme: SP-16 CLASSIC draws TRACK SETTING with saturated track strips",
          "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::Classic;
    fx.shell->selectTrack(1);
    REQUIRE(fx.shell->open("trackSetting")); // TRACK SETTING's pads (HOME has a palette of its own)
    const auto& dl = fx.settle();
    const auto& p = gui::tokens::classic;
    CHECK(images(dl) == 0);
    // The header's PROJECT/BACK key and pad faces have radius 2.
    const auto cmds = dl.commands();
    const auto pad = settingTile(1);
    CHECK(std::any_of(cmds.begin(), cmds.end(), [&](const DrawCmd& d)
                      { return d.op == DrawCmd::Op::Fill && same(d.rect, {29, 58, 113, 78}) && d.radius == 2; }));
    CHECK(std::any_of(cmds.begin(), cmds.end(), [&](const DrawCmd& d)
                      { return d.op == DrawCmd::Op::Fill && same(d.rect, pad) && d.radius == 2; }));
    // Track 1's number strip in the saturated red, the stock 18 × 17 chip; track 2's colour strip in its orange.
    CHECK(hasFill(dl, {pad.x + 8 * 1.6f, pad.y + 9 * 1.6f, 18 * 1.6f, 17 * 1.6f}, 0xFFF04942u));
    CHECK(hasFillColour(dl, 0xFFF26630u));
    // The selected pad carries a two-pixel frame, with the lower right cut at an angle.
    const auto img = snapshot::render(dl, 800, 480);
    const auto pixel = [&](int x, int y) { return img.px[static_cast<std::size_t>(y * img.w + x)]; };
    const auto ring = p.text1 & 0xffffffu;
    CHECK(pixel(22, 211) == ring);
    CHECK(pixel(188, 256) == ring);
    CHECK(pixel(187, 278) != ring);
    CHECK(pixel(171, 278) == ring);
}

TEST_CASE("snapshot.theme: only CLOUD POP centres the HOME deck label under the plug key", "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    const auto skin = GENERATE(Skin::Classic, Skin::DriftOS, Skin::Dark, Skin::Light, Skin::Noir, Skin::CloudPop);
    fx.shell->state().skin = skin;
    constexpr float px = gui::touch::kToCanvas;
    for (int deck = 1; deck <= base::kDecks; ++deck)
    {
        CAPTURE(deck);
        fx.shell->selectTrack(deck);
        const auto* label = textCmd(fx.settle(), "DECK " + std::to_string(deck));
        REQUIRE(label != nullptr);
        CHECK(label->align == (skin == Skin::CloudPop ? gui::Align::Centre : gui::Align::Left));
        const float x = skin == Skin::CloudPop ? 53.5f * px : skin == Skin::Noir ? L::padSlotA.x : gui::tokens::space[4];
        CHECK(label->rect.x == Catch::Approx(x));
    }
}

TEST_CASE("snapshot.theme: Classic HOME joins the deck tab to the knob strip's top edge", "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::Classic;
    const auto& dl = fx.settle();
    constexpr float px = gui::touch::kToCanvas;
    constexpr gui::RectF tab{0, 410 * px, 107 * px, L::columnTop - 410 * px};
    constexpr gui::RectF originalBorder{0, L::stripY - 0.5f, L::canvasW, 1};
    CHECK(hasFill(dl, tab, gui::tokens::classic.surface2));
    CHECK(hasFill(dl, {0, tab.bottom() - 0.5f, L::canvasW, 1}, gui::tokens::classic.surface2));
    CHECK_FALSE(hasFill(dl, originalBorder, gui::tokens::classic.border));
    const auto track = std::find_if(dl.commands().begin(), dl.commands().end(), [&](const DrawCmd& c) {
        return c.op == DrawCmd::Op::Text && c.rect.y >= tab.y && dl.textOf(c) == "DECK 1";
    });
    REQUIRE(track != dl.commands().end());
    CHECK(track->rect.y == tab.y + tab.h / 2 + gui::capMidAboveCentre(gui::baseTextStyle(track->style)));

    fx.shell->state().skin = Skin::Dark;
    CHECK(hasFill(fx.settle(), {0, L::columnTop - 0.5f, L::canvasW, 1}, gui::tokens::dark.border));
}

TEST_CASE("snapshot.theme: Classic HOME centers each deck caption on its knob", "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::Classic;
    const auto& dl = fx.settle();
    constexpr auto p = gui::tokens::classic;
    constexpr std::pair<std::string_view, std::uint32_t> captions[] = {
        {"VOLUME", p.mod}, {"EQ LOW", p.text2}, {"EQ MID", p.text2},
        {"EQ HIGH", p.text2}, {"TEMPO", p.text2}, {"MASTER", p.text2}};
    int n = 0;
    for (const auto& [label, ink] : captions)
    {
        CAPTURE(label);
        const auto cmd = std::find_if(dl.commands().begin(), dl.commands().end(), [&](const DrawCmd& c) {
            return c.op == DrawCmd::Op::Text && c.rect.y > L::columnTop && dl.textOf(c) == label;
        });
        REQUIRE(cmd != dl.commands().end());
        CHECK(cmd->argb == ink);
        CHECK(cmd->rect.x == L::columnCentre(n));
        ++n;
    }
}

TEST_CASE("snapshot.theme: Classic TRACK SETTING caps both ends of both master meter lanes", "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::Classic;
    REQUIRE(fx.shell->open("trackSetting"));
    const auto& dl = fx.settle();
    for (const auto x : {1214.0f, 1230.0f})
    {
        CHECK(hasFill(dl, {x, 221, 8, 1.6f}, gui::tokens::classic.playhead));
        CHECK(hasFill(dl, {x, L::contentBottom - 2 - 1.6f, 8, 1.6f}, gui::tokens::classic.playhead));
    }
}

TEST_CASE("snapshot.theme: Classic HOME leaves clear space on both sides of the four deck titles", "[snapshot][theme]")
{
    gui::screens::DeckOverview decks;
    snapshot::ShellFixture fx;
    fx.views[std::string(gui::screens::kDeckOverview)] = &decks;
    fx.shell->state().skin = Skin::Classic;
    const std::string_view names[] = {"Drums", "Bass", "Organ", "Pad"};
    for (int i = 0; i < base::kDecks; ++i)
        decks[i].name = names[i];
    const auto& dl = fx.settle();
    for (int i = 0; i < base::kDecks; ++i)
    {
        CAPTURE(i);
        const auto* title = textCmd(dl, names[i]);
        REQUIRE(title);
        const auto r = deckCard(i + 1);
        REQUIRE(title->textClip.active());
        CHECK(title->textClip.left == r.x + 8);
        CHECK(title->textClip.right == Catch::Approx(r.right() - 53 * gui::touch::kToCanvas - 5)); // leave LOAD clear
        CHECK(title->rect.x == title->textClip.left);
        CHECK(title->rect.x + snapshot::measure(title->style, names[i]) < title->textClip.right);
    }
}

TEST_CASE("snapshot.theme: Classic TRACK SETTING centers four touch targets with equal clear gutters",
          "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::Classic;
    REQUIRE(fx.shell->open("trackSetting"));
    const auto image = snapshot::render(fx.settle(), 800, 480);
    const auto pixel = [&](int x, int y) { return image.px[static_cast<std::size_t>(y * image.w + x)]; };
    const auto tap = [&](int x, int y)
    {
        hal::ControlEvent e;
        e.kind = Kind::Touch;
        e.control = hal::Control::Screen;
        e.x = static_cast<std::int16_t>(x);
        e.y = static_cast<std::int16_t>(y);
        for (const auto value : {gui::touch::kDown, gui::touch::kUp})
        {
            e.value = value;
            fx.shell->dispatch(e, fx.now);
        }
        fx.settle();
    };
    for (int t = 1; t <= base::kDecks; ++t)
    {
        CAPTURE(t);
        const int x = 18 + 176 * (t - 1);
        for (int gap = 1; gap <= 5; ++gap)
            CHECK(pixel(x - gap, 240) == (gui::tokens::classic.bg & 0xffffffu));
        const int other = t == 1 ? 2 : 1;
        fx.shell->selectTrack(other);
        tap(x - 1, 240);
        tap(x + 171, 240);
        tap(x + 85, 209);
        tap(x + 85, 280);
        REQUIRE(fx.shell->state().selectedTrack == other);
        tap(x + 170, 240);
        CHECK(fx.shell->state().selectedTrack == t);
        fx.shell->selectTrack(other);
        tap(x, 240);
        CHECK(fx.shell->state().selectedTrack == t);
    }
}

TEST_CASE("snapshot.theme: Classic TRACK SETTING scrolls a full sample title beside its take badge",
          "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::Classic;
    REQUIRE(fx.shell->open("trackSetting"));
    fx.settle(); // finish the page fade before starting the name's scroll clock
    auto& sample = fx.shell->state().tracks[0];
    sample.name = "Kick éééééééééééééééééééééé tail";
    sample.unsavedTake = true;
    const double start = fx.now;
    const auto frame = [&](double elapsed) -> const gui::DrawList&
    {
        fx.dl.clear();
        fx.shell->frame(fx.dl, start + elapsed);
        return fx.dl;
    };
    const auto& dl = frame(0);
    const auto image = snapshot::render(dl, 800, 480);
    CHECK(image.px[(210 + 30) * image.w + 18 + 8] == (gui::tokens::classic.surface2 & 0xffffffu));
    const auto* take = textCmd(dl, "UNSAVED TAKE");
    REQUIRE(take != nullptr);
    REQUIRE(take != dl.commands().data());
    const auto& badge = *(take - 1);
    REQUIRE(badge.op == DrawCmd::Op::Fill);
    const auto* title = textCmd(dl, sample.name);
    REQUIRE(title != nullptr);
    REQUIRE(title->textClip.active());
    CHECK(title->style == gui::TextStyleId::ClassicTitle);
    CHECK(title->textClip.right <= badge.rect.x - 8);
    const float head = title->textClip.left, right = title->textClip.right;
    CHECK(title->rect.x == head);
    CHECK(title->scrollPixels == 0);
    CHECK(dl.scrollingText());
    CHECK_FALSE(fx.shell->dirty(start + 1200));
    CHECK(fx.shell->dirty(start + 1234));

    title = textCmd(frame(1801), sample.name);
    REQUIRE(title != nullptr);
    CHECK(title->rect.x == head);
    CHECK(title->textClip.left == head);
    CHECK(title->textClip.right == right);
    CHECK(title->scrollPixels == 18);
    title = textCmd(frame(1810), sample.name);
    REQUIRE(title != nullptr);
    CHECK(title->rect.x == head);
    CHECK(title->scrollPixels == 18);

    const float overflow = snapshot::measure(title->style, sample.name) - (right - head);
    const float pixels = std::ceil(overflow * 0.625f);
    const double end = 1200 + static_cast<double>(pixels) * (1000.0 / 30);
    const auto* tail = textCmd(frame(end + 100), sample.name);
    REQUIRE(tail != nullptr);
    CHECK(tail->scrollPixels == static_cast<int>(pixels));
    const double reset = end + 1200;
    tail = textCmd(frame(reset - 1), sample.name);
    REQUIRE(tail != nullptr);
    CHECK(tail->scrollPixels == static_cast<int>(pixels));
    const auto* restarted = textCmd(frame(reset + 1), sample.name);
    REQUIRE(restarted != nullptr);
    CHECK(restarted->scrollPixels == 0);
    const auto* scrollingAgain = textCmd(frame(reset + 1800), sample.name);
    REQUIRE(scrollingAgain != nullptr);
    CHECK(scrollingAgain->scrollPixels > 0);

    fx.shell->state().reduceMotion = true;
    title = textCmd(frame(reset + 1850), sample.name);
    REQUIRE(title != nullptr);
    CHECK(title->rect.x == head);
    CHECK(title->scrollPixels == 0);
    CHECK(title->textClip.right == right);
    CHECK_FALSE(fx.dl.scrollingText());

    fx.shell->state().reduceMotion = false;
    REQUIRE(fx.shell->open("bpmQuantize"));
    CHECK_FALSE(frame(reset + 2200).scrollingText());
    hal::ControlEvent back;
    back.kind = Kind::Press;
    back.control = hal::Control::Back;
    fx.shell->dispatch(back, start + reset + 2200);
    CHECK(frame(reset + 2500).scrollingText());
    const auto* afterModal = textCmd(fx.dl, sample.name);
    REQUIRE(afterModal != nullptr);
    CHECK(afterModal->scrollPixels == 0);
}

TEST_CASE("snapshot.theme: a page opens and closes in its place in every theme, with no slide", "[snapshot][theme]")
{
    const auto skin = GENERATE(Skin::Dark, Skin::Light, Skin::DriftOS, Skin::Classic, Skin::Noir);
    CAPTURE(static_cast<int>(skin));
    snapshot::ShellFixture fx;
    fx.shell->state().skin = skin;
    fx.settle();
    struct Placed
    {
        std::string text;
        float x, y;
        bool operator== (const Placed&) const = default;
    };
    const auto texts = [&fx]
    {
        std::vector<Placed> out;
        for (const auto& c : fx.dl.commands())
            if (c.op == DrawCmd::Op::Text)
                out.push_back({std::string(fx.dl.textOf(c)), c.rect.x, c.rect.y});
        return out;
    };
    const auto check = [&](std::string_view page)
    {
        CAPTURE(page);
        REQUIRE(fx.shell->current().id == page);
        std::vector<std::vector<Placed>> fading;
        const double entered = fx.now;
        for (const double ms : {0.0, 30.0, 60.0, 120.0}) // the fade takes motion.slow
        {
            fx.dl.clear();
            fx.shell->frame(fx.dl, entered + ms);
            fading.push_back(texts());
        }
        fx.settle();
        const auto settled = texts();
        for (const auto& frame : fading)
            for (const auto& t : frame)
            {
                CAPTURE(t.text, t.x, t.y);
                CHECK(std::find(settled.begin(), settled.end(), t) != settled.end());
            }
        CHECK(fading.back().size() == settled.size()); // the body was drawn, not only the bars around it
    };
    REQUIRE(fx.shell->open("track.menu")); // deeper, which came in from the right
    check("track.menu");
    REQUIRE(fx.shell->open("track.playback"));
    check("track.playback");
    hal::ControlEvent back; // and back up, which came in from the left
    back.kind = Kind::Press;
    back.control = hal::Control::Back;
    fx.shell->dispatch(back, fx.now);
    check("track.menu");
}

TEST_CASE("snapshot.theme: a take on its way has a chip in the status row and a badge on its tile", "[snapshot][theme]")
{
    const auto skin = GENERATE(Skin::Dark, Skin::Light, Skin::DriftOS, Skin::Classic, Skin::Noir);
    snapshot::ShellFixture fx;
    auto& state = fx.shell->state();
    state.skin = skin;
    REQUIRE(fx.shell->open("trackSetting"));
    state.wallClock.set("12:59 PM");
    state.cpuTemp.set("100C");
    state.tracks[3].name = "Loop_04";
    state.tracks[3].unsavedTake = true; // the last take there: the one on its way shows first
    const int elsewhere = state.scene % 16 + 1;
    char named[24];
    std::snprintf(named, sizeof(named), "ARMED S%02d T04", elsewhere);
    struct Look
    {
        gui::TakeInFlight take;
        std::string_view chip, badge;
    };
    for (const auto& look : {Look {{state.scene, 4, true}, "REC T04", "RECORDING"},
                             Look {{state.scene, 4, false}, "ARMED T04", "ARMED"},
                             Look {{elsewhere, 4, false}, named, "UNSAVED TAKE"}})
    {
        CAPTURE(static_cast<int>(skin), look.chip);
        state.take = look.take;
        const auto& dl = fx.settle();
        CHECK(textCmd(dl, look.badge) != nullptr);
        CHECK((textCmd(dl, "UNSAVED TAKE") != nullptr) == (look.badge == "UNSAVED TAKE"));
        const auto* text = textCmd(dl, look.chip);
        REQUIRE(text != nullptr);
        const auto& chip = *(text - 1);
        CHECK(chip.op == (look.take.recording ? DrawCmd::Op::Fill : DrawCmd::Op::Stroke));
        CHECK(chip.rect.w >= snapshot::measure(text->style, look.chip) + 16);
        CHECK(chip.rect.bottom() <= L::statusH);
        // Clear of its neighbours: IN on the right, the CPU temperature on the left.
        const auto *in = textCmd(dl, "IN"), *cpu = textCmd(dl, "100C");
        REQUIRE(in != nullptr);
        REQUIRE(cpu != nullptr);
        CHECK(chip.rect.right() + 8 <= in->rect.x - snapshot::measure(in->style, "IN"));
        CHECK(cpu->rect.x + snapshot::measure(cpu->style, "100C") + 8 <= chip.rect.x);
    }
    state.take = {};
    fx.settle();
    CHECK(textCmd(fx.dl, "ARMED T04") == nullptr);
}

TEST_CASE("snapshot.theme: the MUTE badge never covers the page's name, and its detail is there when it has room",
          "[snapshot][theme]")
{
    const auto skin = GENERATE(Skin::Dark, Skin::Light, Skin::DriftOS, Skin::Classic, Skin::Noir);
    const bool take = GENERATE(false, true), readouts = GENERATE(false, true);
    CAPTURE(static_cast<int>(skin), take, readouts);
    snapshot::ShellFixture fx;
    auto& state = fx.shell->state();
    state.skin = skin;
    if (readouts) // all of them
    {
        state.wallClock.set("12:59 PM");
        state.cpuTemp.set("100C");
        state.syncBadge = "MIDI";
        fx.values.set("ui.showDsp", 0, 1);
    }
    if (take)
        state.take = {state.scene % 16 + 1, 16, false};
    state.padMuteView = gui::UiState::PadMuteView::Mute;
    for (int t = 1; t <= 10; ++t)
        fx.values.set("track.muteMode", state.trackScope(t), 1);
    REQUIRE(fx.shell->open("sampling.edit"));
    const auto& dl = fx.settle();
    const auto* name = textCmd(dl, "SAMPLING/EDIT"); // the row is drawn first
    const auto* mute = textCmd(dl, "MUTE");
    REQUIRE(name != nullptr);
    REQUIRE(name->rect.y < L::statusH);
    REQUIRE(mute != nullptr);
    const float width = snapshot::measure(name->style, "SAMPLING/EDIT") + 12 * name->tracking;
    CHECK(name->rect.x + width + 4 <= (mute - 1)->rect.x);
    CHECK((textCmd(dl, "SOUND 6 \xC2\xB7 STEPS 10") != nullptr) == ! (take && readouts));
}

TEST_CASE("snapshot.theme: Classic scroll uses even steps at the display rate", "[snapshot][theme]")
{
    const struct
    {
        double hz;
        unsigned framesPerStep, hold;
    } cases[] = {{50.0, 2, 30}, {59.94, 2, 36}, {60.0, 2, 36}, {75.0, 3, 30}, {120.0, 4, 36}, {144.0, 5, 35}};
    for (const auto& [hz, framesPerStep, hold] : cases)
    {
        CAPTURE(hz);
        const gui::TextScrollCadence cadence(hz);
        for (std::uint64_t step = 0; step < 128; ++step)
        {
            const auto first = cadence.atFrame(step * framesPerStep);
            const auto last = cadence.atFrame((step + 1) * framesPerStep - 1);
            CHECK(first.step == step);
            CHECK(last.step == step);
            CHECK(first.holdSteps == hold);
        }
    }
}

TEST_CASE("snapshot.theme: Classic name scroll survives a late frame and resumes from its modal hold",
          "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::Classic;
    REQUIRE(fx.shell->open("trackSetting"));
    auto& sample = fx.shell->state().tracks[0];
    sample.name = "Analog percussion overdub from the second rehearsal.wav";
    const gui::TextScrollCadence cadence(60.0);
    const double start = fx.now;
    const auto draw = [&](std::uint64_t opportunity, double time)
    {
        fx.dl.clear();
        fx.shell->frame(fx.dl, start + time, 0.625f, cadence.atFrame(opportunity));
        const auto* title = textCmd(fx.dl, sample.name);
        REQUIRE(title != nullptr);
        return title->scrollPixels;
    };
    CHECK(draw(0, 0) == 0);
    CHECK_FALSE(fx.shell->dirty(start + 5000, cadence.atFrame(73)));
    CHECK(fx.shell->dirty(start + 5000, cadence.atFrame(74)));
    CHECK(draw(74, 5000) == 1);
    CHECK_FALSE(fx.shell->dirty(start + 7000, cadence.atFrame(75)));
    CHECK(draw(76, 7050) == 2);

    REQUIRE(fx.shell->open("bpmQuantize"));
    CHECK(draw(78, 7200) == 2);
    CHECK_FALSE(fx.dl.scrollingText());
    CHECK(draw(408, 12700) == 2);
    fx.shell->back();
    CHECK(draw(432, 13100) == 2);
    CHECK(fx.dl.scrollingText());
    CHECK(draw(434, 13134) == 3);
}

TEST_CASE("snapshot.theme: Classic HOME balances source labels and the four deck actions", "[snapshot][theme]")
{
    gui::screens::DeckOverview decks;
    decks[1].sample = true;
    decks[2].plugin = true;
    decks[3].line = true;
    snapshot::ShellFixture fx;
    fx.views[std::string(gui::screens::kDeckOverview)] = &decks;
    fx.shell->state().skin = Skin::Classic;
    const auto& dl = fx.settle();
    const std::string_view labels[] = {"1", "SMPL 2", "PLUG 3", "IN 4"};
    const std::string_view actions[] = {"LOAD", "LOAD", "PICK", "IN 1-2"};
    for (int i = 0; i < base::kDecks; ++i)
    {
        CAPTURE(i);
        const auto r = deckCard(i + 1);
        const auto source = std::find_if(dl.commands().begin(), dl.commands().end(), [&](const auto& c) {
            return c.op == DrawCmd::Op::Text && dl.textOf(c) == labels[i] && c.rect.y >= r.y && c.rect.y < r.y + 72;
        });
        REQUIRE(source != dl.commands().end());
        CHECK(source->rect.x == r.x + 20);
        CHECK(source->rect.x + snapshot::measure(source->style, labels[i]) < r.x + 160);
        const auto key = std::find_if(dl.commands().begin(), dl.commands().end(), [&](const auto& c) {
            return c.op == DrawCmd::Op::Text && dl.textOf(c) == actions[i] &&
                   c.rect.x == Catch::Approx(r.right() - 26.5f * gui::touch::kToCanvas) &&
                   c.rect.y >= r.y && c.rect.y < r.y + 72;
        });
        REQUIRE(key != dl.commands().end());
        CHECK(snapshot::measure(key->style, actions[i]) < 53 * gui::touch::kToCanvas);
    }
}

TEST_CASE("snapshot.theme: SP-16 CLASSIC draws the TRACK MENU and a popup with its square faces", "[snapshot][theme]")
{
    const auto& p = gui::tokens::classic;
    {
        snapshot::ShellFixture fx;
        fx.shell->state().skin = Skin::Classic;
        REQUIRE(fx.shell->open("track.menu"));
        const auto& dl = fx.settle();
        const gui::RectF frame {16, 152, 1248, 472};
        const auto cmds = dl.commands();
        CHECK(std::any_of(
            cmds.begin(), cmds.end(), [&](const DrawCmd& d)
            { return d.op == DrawCmd::Op::Fill && same(d.rect, frame) && d.argb == p.bg && d.radius == 2; }));
        CHECK(std::any_of(cmds.begin(), cmds.end(), [&](const DrawCmd& d)
                          { return d.op == DrawCmd::Op::Stroke && same(d.rect, frame) && d.argb == 0xFFF04942u; }));
        CHECK(images(dl) == 0);
    }
    snapshot::ShellFixture fx;
    fx.shell->state().skin = Skin::Classic;
    REQUIRE(fx.shell->open("bpmQuantize"));
    const auto& dl = fx.settle();
    CHECK(hasFill(dl, L::canvas, p.overlay));
    CHECK(hasFill(dl, L::modalPanel, p.surface1)); // the panel: a key face, no drop shadow
    CHECK(hasFill(dl, {L::modalPanel.x, L::modalPanel.y, L::modalPanel.w, L::modalTitleH}, p.accentWeak)); // title band
    const auto* title = textCmd(dl, "BPM/QUANTIZE");
    REQUIRE(title != nullptr);
    CHECK(title->align == gui::Align::Left);
    const auto cmds = dl.commands();
    CHECK(std::none_of(
        cmds.begin(), cmds.end(), [&](const DrawCmd& d)
        { return d.op == DrawCmd::Op::Fill && d.argb == gui::theme::withOpacity(gui::tokens::elevation2Shadow, 1); }));
}

TEST_CASE("snapshot.theme: rounded TRACK SETTING pads share number plates and visible edges", "[snapshot][theme]")
{
    snapshot::ShellFixture fx;
    const auto skin = GENERATE(Skin::Light, Skin::Dark, Skin::DriftOS);
    fx.shell->state().skin = skin;
    const auto& p = gui::theme::palette(skin);
    REQUIRE(fx.shell->open("trackSetting"));
    const auto& dl = fx.settle();
    for (int t = 1; t <= base::kDecks; ++t)
    {
        CAPTURE(t);
        const auto r = settingTile(t);
        const gui::RectF edge{r.x + 0.8f, r.y + 0.8f, r.w - 1.6f, r.h - 1.6f};
        const bool loaded = fx.shell->state().tracks[t - 1].hasContent;
        if (loaded || skin != Skin::DriftOS)
            CHECK(hasFill(dl, r, p.surface2));
        CHECK(std::any_of(dl.commands().begin(), dl.commands().end(), [&](const DrawCmd& c)
        {
            return c.op == DrawCmd::Op::Stroke && c.argb == p.border && same(c.rect, edge) &&
                   c.radius == gui::tokens::radiusM - 0.8f;
        }));
        const auto number = std::find_if(dl.commands().begin(), dl.commands().end(), [&](const DrawCmd& c)
        {
            return c.op == DrawCmd::Op::Text && c.rect.x == r.x + 32 && c.rect.y > r.y + 12 && c.rect.y < r.y + 40 &&
                   dl.textOf(c) == std::to_string(t);
        });
        REQUIRE(number != dl.commands().end());
        CHECK(number->argb == (loaded ? gui::theme::trackLabelInk(p) : p.text1));
        const gui::RectF plate{r.x + 16, r.y + 12, 32, 28};
        const auto op = loaded ? DrawCmd::Op::Fill : DrawCmd::Op::Stroke;
        CHECK(std::any_of(dl.commands().begin(), dl.commands().end(), [&](const DrawCmd& c)
                          { return c.op == op && same(c.rect, plate); }));
    }
}

TEST_CASE("snapshot.theme: simultaneous attack and hold have separate touch areas", "[snapshot][theme]")
{
    using Editor = gui::EnvelopeEditor;
    gui::EnvelopeModel m;
    m.holdInf = false;
    m.holdS = m.attackS = 0.25f;
    const auto attack = Editor::handleRect(m, 0);
    const auto hold = Editor::handleRect(m, 1);
    CHECK(attack.bottom() + Editor::kHandleMargin <= hold.y - Editor::kHandleMargin);
    m.holdS = 0.75f;
    CHECK(attack.y == Editor::handleRect(m, 1).y);
}

TEST_CASE("snapshot.theme: SCROLL NAMES is one DISPLAY setting for every theme; OFF shortens long names",
          "[snapshot][theme]")
{
    const auto* s = gui::screens::utility::findSetting("ui.scrollNames");
    REQUIRE(s != nullptr);
    CHECK(s->column.label == "SCROLL NAMES");
    CHECK(s->defaultValue == 1.0f);
    for (const auto skin : {Skin::DriftOS, Skin::Dark, Skin::Light, Skin::Classic, Skin::Noir})
    {
        CAPTURE(static_cast<int>(skin));
        gui::screens::DeckOverview decks;
        snapshot::ShellFixture fx;
        fx.views[std::string(gui::screens::kDeckOverview)] = &decks;
        fx.shell->state().skin = skin;
        auto& sample = decks[0];
        sample.name = "Analog percussion overdub from the second rehearsal.wav";
        const double start = fx.now;
        const auto frame = [&](double elapsed) -> const gui::DrawList&
        {
            fx.dl.clear();
            fx.shell->frame(fx.dl, start + elapsed);
            return fx.dl;
        };
        const auto* title = textCmd(frame(0), sample.name);
        REQUIRE(title != nullptr); // whole, clipped to the tile
        CHECK(title->textClip.active());
        CHECK(title->marquee);
        CHECK(title->scrollPixels == 0); // the hold at the start
        title = textCmd(frame(1801), sample.name);
        REQUIRE(title != nullptr);
        CHECK(title->scrollPixels > 0);
        CHECK(fx.dl.scrollingText());

        fx.values.set("ui.scrollNames", 0, 0); // OFF: shortened in the middle, still
        decks[1].name = sample.name;
        const auto& off = frame(1900);
        CHECK(textCmd(off, sample.name) == nullptr);
        CHECK_FALSE(off.scrollingText());
        const auto fitted = std::count_if(off.commands().begin(), off.commands().end(), [&](const DrawCmd& c) {
            if (c.op != DrawCmd::Op::Text)
                return false;
            const auto t = off.textOf(c);
            return t.starts_with("An") && t.ends_with(".wav") && t.find("…") != t.npos;
        });
        CHECK(fitted == 2); // selected and unselected decks
    }
}

// The GPU backend redraws a scrolling name over the stored screen. The selected tile's outline surrounds its name
// without covering it, so the renderer can keep using the stored screen while the name moves.
TEST_CASE("snapshot.theme: HOME scrolls only the selected deck name over the stored screen",
          "[snapshot][theme]")
{
    const auto skin = GENERATE(Skin::DriftOS, Skin::Dark, Skin::Light, Skin::Classic, Skin::Noir);
    CAPTURE(static_cast<int>(skin));
    gui::screens::DeckOverview decks;
    snapshot::ShellFixture fx;
    fx.views[std::string(gui::screens::kDeckOverview)] = &decks;
    auto& state = fx.shell->state();
    state.skin = skin;
    REQUIRE(state.selectedTrack == 1);
    const gui::TextScrollCadence cadence(60.0);
    const auto draw = [&](std::uint64_t opportunity)
    {
        fx.dl.clear();
        fx.shell->frame(fx.dl, fx.now + static_cast<double>(opportunity) * 1000.0 / 60.0, 0.625f,
                        cadence.atFrame(opportunity));
        return snapshot::namesOnTop(fx.dl);
    };
    auto& selected = decks[0];
    selected.name = "Analog percussion overdub from the second rehearsal.wav";
    auto names = draw(0);
    const auto* name = textCmd(fx.dl, selected.name);
    REQUIRE(name != nullptr);
    CHECK(name->marquee);
    REQUIRE(names.names >= 1);
    CHECK(names.outlined); // the console frames the selected deck in every theme
    CHECK(names.onTop == names.names);

    // Even when every name overflows, only the selected name moves.
    constexpr std::string_view otherName =
        "Long sample name from a different recording session with a separate take number and microphone.wav";
    for (std::size_t i = 1; i < decks.size(); ++i)
    {
        decks[i].name = otherName;
    }
    names = draw(200);
    CHECK(names.names == 1);
    CHECK(names.onTop == 1);
    name = textCmd(fx.dl, selected.name);
    REQUIRE(name != nullptr);
    CHECK(name->scrollPixels > 0);
    const auto* other = textCmd(fx.dl, otherName);
    REQUIRE(other != nullptr);
    CHECK(other->textClip.active());
    CHECK_FALSE(other->marquee);
    CHECK(other->scrollPixels == 0);

    fx.shell->selectTrack(2);
    draw(202);
    names = draw(302);
    CHECK(names.names == 1);
    CHECK(names.onTop == 1);
    other = textCmd(fx.dl, otherName);
    REQUIRE(other != nullptr);
    CHECK(other->marquee);
    CHECK(other->scrollPixels > 0);
    name = textCmd(fx.dl, selected.name);
    REQUIRE(name != nullptr);
    CHECK_FALSE(name->marquee);
    CHECK(name->scrollPixels == 0);

    decks[2].name = "Hat";
    fx.shell->selectTrack(3);
    CHECK(draw(304).names == 0);
    CHECK_FALSE(fx.shell->textScrollPending());
}
