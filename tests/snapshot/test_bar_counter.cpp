// The header's bar counter (gui/widgets/BarCounter.h), below BAR:BEAT:STEP in every theme: which bars the pattern
// plays, how far the last one runs, the bar being heard and the bar in view.
#include "snapshot/Fixture.h"

#include "gui/core/Layout.h"
#include "gui/screens/lfo/LfoView.h"
#include "gui/theme/CloudPop.h"
#include "gui/widgets/BarCounter.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>

namespace
{
using gui::BarCounter;
using gui::DrawCmd;
using gui::theme::Skin;
namespace L = gui::layout;

constexpr Skin kSkins[] = {Skin::Dark, Skin::Light, Skin::DriftOS, Skin::Classic, Skin::Noir};
constexpr float kPixel = 1.6f; // one of the panel's, in canvas units

bool hasText(const gui::DrawList& dl, std::string_view text)
{
    return std::any_of(dl.commands().begin(), dl.commands().end(),
                       [&](const DrawCmd& c) { return c.op == DrawCmd::Op::Text && dl.textOf(c) == text; });
}
const DrawCmd* bubblesIn(const gui::DrawList& dl, int height = 39)
{
    for (const auto& c : dl.commands())
        if (c.op == DrawCmd::Op::Image && c.rect.y >= L::ctlY && c.rect.bottom() <= L::ctlY + L::ctlH &&
            c.image->width == 66 && c.image->height == height)
            return &c;
    return nullptr;
}
bool onPixels(float v)
{
    return std::abs(v / kPixel - std::round(v / kPixel)) < 0.01f;
}
// The state under test: `steps` long, bar `shown` in view, bar `play` heard (-1 = stopped).
void setBars(gui::UiState& st, int steps, int shown, int play, int maxBars = base::kBarsPerPattern, bool playing = true)
{
    st.patternSteps = steps;
    st.maxBars = maxBars;
    st.playBar = play;
    st.playing = playing && play >= 0;
    st.bars = {};
    st.bars.setFollows(false, false);
    st.bars.setCount(base::barCount(steps));
    st.bars.select(shown);
}
// The canvas colour at the middle of `r`, `render`ed at the unit's own size.
std::uint32_t inkAt(const snapshot::Image& img, gui::RectF r)
{
    const auto x = static_cast<int>((r.x + r.w / 2) / kPixel), y = static_cast<int>((r.y + r.h / 2) / kPixel);
    return img.px[static_cast<std::size_t>(y * img.w + x)];
}
std::uint32_t rgb(std::uint32_t argb)
{
    return argb & 0x00FFFFFFu;
}
// SHIFT's AT and LFO keys show where the app offers their routes.
struct NoRoutes final : gui::screens::QuickRoutes
{
    Result route(std::string_view, bool, int) const override { return {}; }
    void unlink(std::string_view, bool) const override {}
};
} // namespace

// The DJ header shows the deck clock below BPM and CLOCK, even when a pattern has a different length.
TEST_CASE("snapshot.bars: the performance header follows the deck clock in four and eight bar mode",
          "[snapshot][theme][bar-counter]")
{
    for (const auto skin : kSkins)
    {
        snapshot::ShellFixture fx;
        auto& st = fx.shell->state();
        st.skin = skin;
        for (const auto page : {"home", "track.menu", "waves.four", "waves.two"})
        {
            REQUIRE(fx.shell->open(page));
            for (const int bars : {base::kStockBarsPerPattern, base::kBarsPerPattern})
            {
                setBars(st, 16, 0, 0, bars);
                for (int active = 0; active < bars; ++active)
                {
                    CAPTURE(page, static_cast<int>(skin), bars, active);
                    st.clockBar = active;
                    const auto& dl = fx.settle();
                    REQUIRE(hasText(dl, "BPM"));
                    REQUIRE(hasText(dl, "CLOCK"));
                    CHECK_FALSE(hasText(dl, "BAR:BEAT:STEP"));
                    const auto& p = gui::theme::palette(skin == Skin::Noir ? Skin::Classic : skin);
                    const auto lit = bars == 8 && active < 4 ? p.play :
                                     p.driftos ? gui::theme::trackColour(p, 11) : p.accent;
                    int cells = 0;
                    for (const auto& c : dl.commands())
                    {
                        if (c.op != DrawCmd::Op::Fill || cells >= bars)
                            continue;
                        constexpr gui::RectF lights {88 * kPixel, 31 * kPixel, 119 * kPixel, 50 * kPixel};
                        const auto r = BarCounter::cell(lights, bars, cells);
                        if (c.rect.x != r.x || c.rect.y != r.y || c.rect.w != r.w || c.rect.h != r.h)
                            continue;
                        CHECK((c.argb == lit) == (cells == active));
                        ++cells;
                    }
                    CHECK(cells == bars);
                }
            }
        }
    }
}

TEST_CASE("snapshot.bars: the counter stays clear of the readout; only NOIR drops the BAR:BEAT:STEP caption",
          "[snapshot][theme][bar-counter]")
{
    for (const auto skin : kSkins)
        for (const std::string_view screen : {"trackSetting", "track.playback"})
        {
            CAPTURE(static_cast<int>(skin), screen);
            snapshot::ShellFixture fx;
            fx.shell->state().skin = skin;
            REQUIRE(fx.shell->open(screen));
            const auto slot = screen == "trackSetting" ? L::menuPosition : L::slotD;
            const auto top = static_cast<int>(std::lround(BarCounter::cell(slot, 8, 0).y / kPixel));
            fx.shell->state().position.set("003:02:04");
            CHECK(hasText(fx.settle(), "003:02:04"));
            CHECK(hasText(fx.dl, "BAR:BEAT:STEP") == (skin != Skin::Noir)); // NOIR shows the figures alone
            CHECK_FALSE(hasText(fx.dl, "POSITION"));
            const auto digits = snapshot::render(fx.dl, 800, 480);
            fx.shell->state().position.set("888:08:08");
            const auto wide = snapshot::render(fx.settle(), 800, 480);
            // The lowest pixel row the figures touch ends at least three pixels above the cells.
            int lowest = 0;
            for (int y = 0; y < 90; ++y)
                for (int x = 0; x < digits.w; ++x)
                    if (const auto i = static_cast<std::size_t>(y * digits.w + x); digits.px[i] != wide.px[i])
                        lowest = y;
            CHECK(lowest > top - 20);
            CHECK(lowest <= top - 4);
        }
}

TEST_CASE("snapshot.bars: every header's caption and bars stand two pixels above the keys' rows, the readout three",
          "[snapshot][theme][bar-counter]")
{
    for (const auto skin : kSkins)
        for (const std::string_view screen : {"trackSetting", "track.playback", "shift"})
        {
            CAPTURE(static_cast<int>(skin), screen);
            snapshot::ShellFixture fx;
            const NoRoutes routes;
            fx.views["mod.quick"] = &routes;
            auto& st = fx.shell->state();
            st.skin = skin;
            st.position.set("003:02:04");
            REQUIRE(fx.shell->open(screen == "shift" ? "track.playback" : screen));
            st.shift = screen == "shift";
            const auto& dl = fx.settle();
            // The middle of a header text's capitals, in the panel's pixels.
            const auto line = [&](std::string_view text)
            {
                for (const auto& c : dl.commands())
                    if (c.op == DrawCmd::Op::Text && c.rect.y < L::bodyY && dl.textOf(c) == text)
                        return (c.rect.y - gui::capMidAboveCentre(c.style)) / kPixel;
                return -1.0f;
            };
            REQUIRE(line("BPM") > 0);
            REQUIRE(line("120.0") > 0);
            CHECK(line("120.0") - line("003:02:04") == Catch::Approx(3).margin(0.01));
            if (skin != Skin::Noir)
                CHECK(line("BPM") - line("BAR:BEAT:STEP") == Catch::Approx(2).margin(0.01));
            // The bar in view is marked below the readout, three pixels above the keys' lower edge.
            const auto accent = gui::theme::palette(skin).accent;
            const float bottom = L::ctlY + L::ctlH - 3 * kPixel;
            CHECK(std::any_of(dl.commands().begin(), dl.commands().end(),
                              [&](const DrawCmd& c) {
                                  return c.op == DrawCmd::Op::Fill && c.argb == accent && c.rect.h < 2.5f * kPixel &&
                                         std::abs(c.rect.bottom() - bottom) < 0.01f;
                              }));
        }
}

TEST_CASE("snapshot.bars: Bubble Pop marks four beats and sixteen steps without free-running",
          "[snapshot][theme][bar-counter]")
{
    snapshot::ShellFixture fx;
    auto& st = fx.shell->state();
    st.skin = Skin::CloudPop;
    REQUIRE(fx.shell->open("trackSetting"));
    setBars(st, 80, 3, 1);
    std::array<std::uint32_t, 60 * 20> start {}, previous {};
    std::uint64_t serial = 0;
    const auto extractBeat = [](const gui::Image& face) {
        std::array<std::uint32_t, 60 * 20> pixels {};
        for (int y = 0; y < 20; ++y)
            std::copy_n(face.pixels + y * face.stride + (face.width - 60) / 2, 60, pixels.data() + y * 60);
        return pixels;
    };
    for (int i = 0; i < base::kStepsPerBar; ++i)
    {
        st.position.format("002:%02d:%02d", 1 + i / 4, 1 + i % 4);
        const auto* icon = bubblesIn(fx.settle());
        REQUIRE(icon != nullptr);
        REQUIRE(icon->image->persistent);
        const auto& face = *icon->image;
        const auto frame = extractBeat(face);
        if (i == 0)
            start = frame;
        else
        {
            CHECK(frame != previous);
            CHECK(face.serial == serial + 1);
            REQUIRE(face.dirty.size() == 1);
            CHECK(face.dirty.front().h == 20);
        }
        previous = frame;
        serial = face.serial;
        // The number cuts through the centre. Check the whole bubble, not a
        // single pixel that can move between the numeral, glass and highlight.
        for (int beat = 0; beat < 4; ++beat)
        {
            int lime = 0;
            for (int y = 0; y < 20; ++y)
                for (int x = beat * 15; x < (beat + 1) * 15; ++x)
                {
                    const auto pixel = frame[y * 60 + x];
                    if ((pixel >> 24) > 192 && ((pixel >> 8) & 255u) > (pixel & 255u) + 45)
                        ++lime;
                }
            CHECK((lime > 60) == (beat == i / 4));
        }
    }
    st.playing = false;
    fx.now += 1000;
    REQUIRE(bubblesIn(fx.settle()) != nullptr);
    CHECK(extractBeat(*bubblesIn(fx.dl)->image) == previous);
    st.position.set("-01:04:04");
    REQUIRE(bubblesIn(fx.settle()) != nullptr);
    CHECK(extractBeat(*bubblesIn(fx.dl)->image) == previous);
    st.position.set("003:01:01");
    REQUIRE(bubblesIn(fx.settle()) != nullptr);
    CHECK(extractBeat(*bubblesIn(fx.dl)->image) == start);
    const auto* full = bubblesIn(fx.dl)->image;
    fx.shell->home();
    REQUIRE(bubblesIn(fx.settle()) == nullptr);
    const auto* console = bubblesIn(fx.dl, 6);
    REQUIRE(console != nullptr);
    CHECK(console->image->pixels == full->pixels + (full->height - 6) * full->stride);
    CHECK(extractBeat(*full) == start);
    REQUIRE(fx.shell->open("trackSetting"));
    REQUIRE(bubblesIn(fx.settle()) != nullptr);
    CHECK(extractBeat(*bubblesIn(fx.dl)->image) == start);
}

TEST_CASE("snapshot.bars: Cloud Pop draws round glass bars in one reusable row", "[snapshot][theme][bar-counter]")
{
    const auto& p = gui::theme::palette(Skin::CloudPop);
    const auto slot = gui::theme::cloud::barStrip(L::menuPosition);
    for (const int count : {base::kStockBarsPerPattern, base::kBarsPerPattern})
    {
        gui::DrawList dl;
        gui::BarCounterModel m {count, count * base::kStepsPerBar, 0, 0, true};
        const auto draw = [&] {
            dl.clear();
            BarCounter::build(dl, p, L::menuPosition, m, "001:01:01");
            REQUIRE(dl.commands().size() == 2);
            const auto& row = dl.commands().front();
            REQUIRE(row.op == DrawCmd::Op::Image);
            REQUIRE(row.image->persistent);
            CHECK(row.rect.bottom() + kPixel == Catch::Approx(dl.commands().back().rect.y));
            return row.image;
        };
        const auto* image = draw();
        const auto serial = image->serial;
        const float origin = dl.commands().front().rect.x;
        constexpr int size = 6;
        REQUIRE(image->height >= size);
        const auto* beads = image->pixels + (image->height - size) * image->stride;
        for (int bar = 0; bar < count; ++bar)
        {
            const auto cell = BarCounter::cell(slot, count, bar);
            const int left = static_cast<int>(std::lround((cell.x - origin + cell.w / 2) / kPixel)) - size / 2;
            REQUIRE(left >= 0);
            REQUIRE(left + size <= image->width);
            const auto at = [&](int x, int y) { return beads[y * image->stride + left + x]; };
            CHECK(at(0, 0) == 0);
            CHECK(at(size - 1, size - 1) == 0);
            CHECK((at(1, 0) >> 24) > 0);
            CHECK((at(1, 0) >> 24) < 255);
            CHECK(at(1, 1) == 0xffffffffu);
            CHECK(at(2, 2) != at(2, size - 2));
        }
        ++m.shown;
        image = draw();
        CHECK(image->serial == serial);
        ++m.play;
        image = draw();
        CHECK(image->serial > serial);
        REQUIRE(image->dirty.size() == 1);
        CHECK(image->dirty.front().h == size);
        m.steps = base::kStepsPerBar + 1;
        image = draw();
        const int next = static_cast<int>(std::lround((BarCounter::cell(slot, count, 1).x - origin) / kPixel));
        const auto* line = beads + image->stride * (size / 2);
        CHECK(line[next] != line[next + 1]);
        CHECK(line[next + 1] != 0);
    }
}

TEST_CASE("snapshot.bars: the cells stand apart on whole pixels inside every header layout", "[snapshot][bar-counter]")
{
    // The menu's and the track screens' slot, then both while SHIFT shows the AT and LFO keys (ContextBar.cpp).
    const gui::RectF slots[] = {
        L::menuPosition, L::slotD, {475, L::positionY, 122, L::ctlH}, {523, L::positionY, 138, L::ctlH}};
    for (const auto& slot : slots)
        for (const int bars : {base::kStockBarsPerPattern, base::kBarsPerPattern})
        {
            CAPTURE(slot.x, slot.w, bars);
            float right = slot.x;
            for (int bar = 0; bar < bars; ++bar)
            {
                const auto c = BarCounter::cell(slot, bars, bar);
                const auto mark = BarCounter::viewMark(c);
                CHECK(c.x >= right + (bar == 0 ? 0 : 1.9f * kPixel));
                CHECK(c.w >= 6.9f * kPixel);
                CHECK(mark.y > c.bottom());
                CHECK(mark.bottom() < slot.bottom());
                for (const float edge : {c.x, c.y, c.right(), c.bottom(), mark.y, mark.bottom()})
                    CHECK(onPixels(edge));
                right = c.right();
            }
            CHECK(right <= slot.right());
            // Centred to a pixel.
            const float left = BarCounter::cell(slot, bars, 0).x;
            CHECK(std::abs((left - slot.x) - (slot.right() - right)) <= 1.01f * kPixel);
        }
    // 4 BARS spans the same width, and bars 5–8 stand a little apart from 1–4.
    const auto at = [](int bars, int bar) { return BarCounter::cell(L::menuPosition, bars, bar); };
    CHECK(at(4, 0).x == at(8, 0).x);
    CHECK(at(4, 3).right() == Catch::Approx(at(8, 7).right()));
    CHECK(at(8, 4).x - at(8, 3).right() > at(8, 3).x - at(8, 2).right());
}

TEST_CASE("snapshot.bars: a last bar cut short is filled as far as it plays", "[snapshot][bar-counter]")
{
    const auto c = BarCounter::cell(L::menuPosition, base::kBarsPerPattern, 2);
    CHECK(BarCounter::filled(c, 32, 2) == 0);
    CHECK(BarCounter::filled(c, 33, 2) == Catch::Approx(kPixel)); // one step still shows
    CHECK(BarCounter::filled(c, 40, 2) == Catch::Approx(4 * kPixel));
    CHECK(BarCounter::filled(c, 48, 2) == Catch::Approx(c.w));
    CHECK(BarCounter::filled(c, 128, 2) == Catch::Approx(c.w));
    for (int steps = 33; steps < 48; ++steps)
        CHECK(BarCounter::filled(c, steps, 2) <= BarCounter::filled(c, steps + 1, 2));
}

TEST_CASE("snapshot.bars: length, the bar heard and the bar in view read apart on the panel in every theme",
          "[snapshot][theme][bar-counter]")
{
    for (const auto skin : kSkins)
    {
        CAPTURE(static_cast<int>(skin));
        const auto& p = gui::theme::palette(skin);
        snapshot::ShellFixture fx;
        auto& st = fx.shell->state();
        st.skin = skin;
        REQUIRE(fx.shell->open("trackSetting"));
        const auto cell = [&](int bar) { return BarCounter::cell(L::menuPosition, st.maxBars, bar); };
        const auto mark = [&](int bar) { return BarCounter::viewMark(cell(bar)); };
        const auto picture = [&] { return snapshot::render(fx.settle(), 800, 480); };

        setBars(st, 80, 3, 1); // five bars, bar 4 in view, bar 2 heard
        auto img = picture();
        const auto greenDim = inkAt(img, cell(0));
        const auto blueDim = inkAt(img, cell(4));
        const auto blueActive = rgb(skin == Skin::Noir ? p.play : skin == Skin::DriftOS ? gui::theme::trackColour(p, 11) : p.accent);
        CHECK(inkAt(img, cell(1)) == rgb(p.play));
        CHECK(greenDim != rgb(p.play));
        if (skin != Skin::Noir)
            CHECK(greenDim != blueDim);
        CHECK(blueDim != rgb(p.bg));
        CHECK(blueDim != blueActive);
        for (const int bar : {2, 3})
            CHECK(inkAt(img, cell(bar)) == greenDim);
        for (const int bar : {5, 6, 7})
        {
            CHECK(inkAt(img, cell(bar)) != greenDim);
            CHECK(inkAt(img, cell(bar)) != blueDim);
            CHECK(inkAt(img, cell(bar)) != rgb(p.bg)); // still counted
        }
        CHECK(blueDim != inkAt(img, cell(5)));
        for (int bar = 0; bar < base::kBarsPerPattern; ++bar)
            CHECK((inkAt(img, mark(bar)) == rgb(p.accent)) == (bar == 3));

        setBars(st, 80, 4, 4); // playing bar 5 (blue bank)
        CHECK(inkAt(picture(), cell(4)) == blueActive);

        setBars(st, 80, 1, 1); // the bar in view is the one heard: both marks
        img = picture();
        CHECK(inkAt(img, cell(1)) == rgb(p.play));
        CHECK(inkAt(img, mark(1)) == rgb(p.accent));

        setBars(st, 80, 1, 1, base::kBarsPerPattern, false); // paused in it
        const auto paused = p.text1;
        CHECK(inkAt(picture(), cell(1)) == rgb(paused));
        setBars(st, 80, 1, -1); // stopped
        CHECK(inkAt(picture(), cell(1)) == greenDim);

        setBars(st, 48, 0, 2, base::kStockBarsPerPattern); // 4 BARS: four blue cells, three of them in the pattern
        img = picture();
        CHECK(inkAt(img, cell(0)) == blueDim);
        CHECK(inkAt(img, cell(1)) == blueDim);
        if (skin != Skin::Noir)
            CHECK(inkAt(img, cell(0)) != greenDim);
        CHECK(inkAt(img, cell(2)) == blueActive);
        CHECK(inkAt(img, cell(3)) != blueDim);
        CHECK(inkAt(img, cell(3)) != rgb(p.bg));
    }
}

// Hidden: the header in each theme and state for a person to judge (`tests_snapshot '[bar-gallery]'`), written as
// <artifacts>/bars-<skin>-<screen>-<state>.ppm at the unit's 800 × 480.
TEST_CASE("snapshot.bars gallery", "[.][bar-gallery]")
{
    struct State
    {
        std::string_view name, position;
        int steps, shown, play, maxBars;
    };
    constexpr State states[] = {{"full", "003:02:04", 128, 2, 2, 8},
                                {"partial", "002:01:03", 88, 4, 1, 8},
                                {"stopped", "001:01:01", 16, 0, -1, 8},
                                {"four", "001:04:02", 48, 1, 0, 4}};
    constexpr std::string_view names[] = {"dark", "light", "driftos", "classic", "noir"};
    for (std::size_t i = 0; i < std::size(kSkins); ++i)
        for (const std::string_view screen : {"home", "track.menu", "shift"})
            for (const auto& s : states)
            {
                snapshot::ShellFixture fx;
                const NoRoutes routes;
                fx.views["mod.quick"] = &routes;
                auto& st = fx.shell->state();
                st.skin = kSkins[i];
                st.position.set(s.position);
                setBars(st, s.steps, s.shown, s.play, s.maxBars);
                if (screen == "track.menu")
                    REQUIRE(fx.shell->open(screen));
                st.shift = screen == "shift";
                snapshot::writePpm(snapshot::render(fx.settle(), 800, 480),
                                   std::string(APP_ARTIFACT_DIR) + "/bars-" + std::string(names[i]) + "-" +
                                       std::string(screen) + "-" + std::string(s.name) + ".ppm");
            }
}
