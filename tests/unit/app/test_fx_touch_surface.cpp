// Touch the actual device chain through the panel's 800 x 480 coordinate transform.
#include "app/GuiHost.h"
#include "domain/FxEdits.h"
#include "edit/CommandBus.h"
#include "fx/EffectRegistryOrder.h"
#include "gui/core/Touch.h"
#include "gui/render/OffscreenRenderer.h"
#include "gui/screens/effects/FxView.h"
#include "model/Project.h"
#include "platform/shared/display/MemorySurface.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace
{
using base::FxSlot;
using Type = model::EffectType;
using Phase = hal::TouchEvent::Kind;
using Kind = hal::ControlEvent::Kind;
using Key = hal::Control;

constexpr Type stock[] = {Type::Chorus,      Type::Flanger, Type::ParametricEq2, Type::MultiModeFilter,
                          Type::InsertDelay, Type::Reverb,  Type::LoFi,          Type::Distortion,
                          Type::Compressor,  Type::Phaser,  Type::Ducker};

struct Rack
{
    edit::CommandBus bus;
    app::GuiHost host{bus, nullptr, APP_SOURCE_DIR "/resources/atlas"};
    gui::Shell& shell = host.shell();
    gui::DrawList dl;
    double now = 1000;
    int address = 0;

    void draw()
    {
        dl.clear();
        shell.frame(dl, now += 300);
    }
    void open(Type type, FxSlot slot = FxSlot::Fx1)
    {
        address = static_cast<int>(slot);
        REQUIRE(domain::selectFxType(bus, address, 0, 0, type));
        shell.state().rackSlot = slot;
        REQUIRE(shell.open(base::insertFxUnit(slot) >= 0 ? "track.rack" : "mixer.busFx"));
        for (int i = 0; i < 4; ++i)
            draw();
    }
    const auto& model() const { return domain::fxSlotOf(bus.project(), address, 0, 0); }
    const auto& view() const { return shell.viewAs<gui::screens::FxSlotsView>("fx.slots")->slots[address]; }
    double column(int i) { return host.router().values().get(view().columns[i], shell.state().trackScope()); }
    void touch(Phase phase, float x, float y)
    {
        const auto px = [](float c) { return static_cast<int>(std::lround(c / gui::touch::kToCanvas)); };
        host.touch({phase, px(x), px(y)}, ++now);
    }
    void drag(float x, float y, float dx, float dy)
    {
        touch(Phase::Down, x, y);
        touch(Phase::Move, x + dx / 2, y + dy / 2);
        draw();
        touch(Phase::Move, x + dx, y + dy);
        touch(Phase::Up, x + dx, y + dy);
        draw();
    }
    bool dials() const
    {
        return std::ranges::any_of(dl.commands(),
                                   [](const auto& c)
                                   {
                                       return c.op == gui::DrawCmd::Op::Fill && c.rect.y >= 376 &&
                                              (c.radius == 26 || c.radius == 39) && c.rect.w == 2 * c.radius &&
                                              c.rect.h == c.rect.w;
                                   });
    }
};
} // namespace

TEST_CASE("STOCK follows the picker on inserts and buses while NEW keeps its rotaries", "[app][fx-touch-surface]")
{
    REQUIRE(std::size(stock) == fx::stockStyleIds().size());
    for (auto type : stock)
    {
        Rack r;
        r.open(type);
        CAPTURE(r.view().effect);
        CHECK(r.view().stock);
        CHECK_FALSE(r.dials());
        const auto before = r.model().params;
        r.drag(250, 456, 0, 0);
        CHECK(r.model().params == before);
        if (type == Type::ParametricEq2 || type == Type::MultiModeFilter)
            r.drag(100, 575, 160, 0); // Q or gain, below the existing handle editor
        else
            r.drag(250, 456, -128, 72);
        if (r.model().params == before)
            r.drag(250, 456, 128, -72);
        CHECK(r.model().params != before);
    }
    Rack other;
    other.open(Type::TapeEcho);
    CHECK_FALSE(other.view().stock);
    CHECK(other.dials());
}

TEST_CASE("STOCK graph pairs pick up without jumping and undo as a stroke", "[app][fx-touch-surface]")
{
    Rack r;
    r.open(Type::Chorus);
    r.bus.checkpoint();
    const auto start = r.model().params;
    const auto depth = r.bus.history().undoDepth();
    r.drag(480, 478, 4, 3);
    CHECK(r.bus.history().undoDepth() == depth);
    r.drag(480, 478, 160, 54);
    CHECK(r.column(0) > start[0]);
    CHECK(r.column(1) < start[1]);
    CHECK(r.bus.history().undoDepth() == depth + 1);
    REQUIRE(r.bus.undo());
    CHECK(r.model().params == start);
    r.drag(565, 575, 0, 0); // change axes to DELAY and PHASE
    CHECK(r.model().params == start);
    r.drag(480, 478, 156, 0);
    CHECK(r.column(3) > start[3]);
    CHECK(r.model().params[2] == start[2]);
    CHECK(r.model().params[0] == start[0]);
    CHECK(r.model().params[1] == start[1]);
}

TEST_CASE("STOCK rack sends and master edit only the chosen device", "[app][fx-touch-surface]")
{
    for (auto slot : {FxSlot::Send, FxSlot::SendB1, FxSlot::Master})
    {
        CAPTURE(static_cast<int>(slot));
        Rack r;
        r.open(Type::SendDelay, slot);
        CHECK(r.view().stock);
        CHECK_FALSE(r.dials());
        const auto start = r.model().params;
        r.host.control({Kind::Press, Key::Step2}, ++r.now);
        r.drag(460, 450, 158, 64);
        REQUIRE(r.model().params == start);
        r.host.control({Kind::Release, Key::Step2}, ++r.now);
        r.drag(460, 450, 158, 64);
        CHECK(r.column(0) > start[0]);
        CHECK(r.column(1) < start[1]);
        CHECK(domain::fxSlotOf(r.bus.project(), 0, 0, 0).type == Type::Off);
    }
}

TEST_CASE("STOCK graph writes both axes to the held steps in one undo", "[app][fx-touch-surface]")
{
    Rack r;
    r.open(Type::Chorus);
    const auto scope = r.shell.state().trackScope();
    const auto start = r.model().params;
    auto& values = r.host.router().values();
    r.host.control({Kind::Press, Key::Step2}, ++r.now);
    r.host.control({Kind::Press, Key::Step4}, ++r.now);
    r.draw();
    r.bus.checkpoint();
    const auto depth = r.bus.history().undoDepth();
    r.drag(480, 460, 144, 65);
    CHECK(r.model().params == start);
    CHECK(r.bus.history().undoDepth() == depth + 1);
    float v = 0;
    for (int i : {0, 1})
    {
        const auto key = r.view().columns[i];
        REQUIRE(values.lockOf(key, scope, 2, v));
        CHECK(v != Catch::Approx(start[i]));
        const auto second = v;
        CHECK_FALSE(values.lockOf(key, scope, 3, v));
        REQUIRE(values.lockOf(key, scope, 4, v));
        CHECK(v == second);
    }
    REQUIRE(r.bus.undo());
    for (int i : {0, 1})
        for (int step : {2, 4})
            CHECK_FALSE(values.lockOf(r.view().columns[i], scope, step, v));
}

TEST_CASE("STOCK graph yields to a conflicting encoder and a changed binding", "[app][fx-touch-surface]")
{
    Rack r;
    r.open(Type::Chorus);
    r.touch(Phase::Down, 480, 460);
    r.touch(Phase::Move, 600, 510);
    r.draw();
    const auto moved = r.model().params;
    SECTION("encoder")
    {
        r.host.control({Kind::Turn, Key::Knob1, 4}, ++r.now);
        CHECK(r.model().params != moved);
    }
    SECTION("popup")
    {
        ++r.shell.state().popupSerial;
    }
    SECTION("change of step selection")
    {
        r.host.control({Kind::Press, Key::Step3}, ++r.now);
    }
    const auto taken = r.model().params;
    r.touch(Phase::Move, 850, 550);
    r.touch(Phase::Up, 850, 550);
    r.draw();
    CHECK(r.model().params == taken);
    float lock = 0;
    CHECK_FALSE(r.host.router().values().lockOf(r.view().columns[0], r.shell.state().trackScope(), 3, lock));
}

TEST_CASE("STOCK compressor follows the SHIFT encoder assignment and drops stale strokes", "[app][fx-touch-surface]")
{
    Rack r;
    r.open(Type::Compressor);
    const auto start = r.model().params;
    r.host.control({Kind::Press, Key::Shift}, ++r.now);
    r.draw();
    const auto key = r.view().shiftColumns[0];
    REQUIRE_FALSE(key.empty());
    r.touch(Phase::Down, 480, 460);
    r.touch(Phase::Move, 480, 398);
    r.draw();
    const auto shifted = r.host.router().values().get(key, r.shell.state().trackScope());
    CHECK(shifted > 0);
    CHECK(r.model().params == start);
    r.host.control({Kind::Release, Key::Shift}, ++r.now);
    r.touch(Phase::Move, 360, 380);
    r.touch(Phase::Up, 360, 380);
    CHECK(r.model().params == start);
    CHECK(r.host.router().values().get(key, r.shell.state().trackScope()) == shifted);
}

TEST_CASE("STOCK faders preserve the selected pair and use the strip's SHIFT reset", "[app][fx-touch-surface]")
{
    Rack r;
    r.open(Type::Chorus);
    r.drag(560, 570, 0, 0); // choose DELAY and PHASE
    const auto before = r.model().params;
    r.drag(940, 570, 168, 0);
    CHECK(r.column(5) > 0);
    r.host.control({Kind::Press, Key::Shift}, ++r.now);
    r.drag(1160, 570, 0, 0);
    r.host.control({Kind::Release, Key::Shift}, ++r.now);
    CHECK(r.model().params == before);
    r.drag(480, 460, 155, 0);
    CHECK(r.column(3) > before[3]);
    CHECK(r.column(0) == Catch::Approx(before[0]));
}

TEST_CASE("STOCK synced delay follows the division grid and isolates the other axes", "[app][fx-touch-surface]")
{
    Rack r;
    r.open(Type::InsertDelay);
    REQUIRE(domain::setFxOption(r.bus, r.address, 0, 0, "sync", 1));
    r.draw();
    const auto time = r.view().columns[0];
    REQUIRE(time.ends_with(".div"));
    const auto* spec = r.host.router().values().spec(time);
    REQUIRE(spec);
    const auto start = r.model().params;
    r.drag(480, 460, start[0] < 0.5 ? 204 : -204, 3);
    const auto grid = r.column(0) / static_cast<double>(spec->fineStep);
    CHECK(grid == Catch::Approx(std::round(grid)).margin(0.0001));
    CHECK(r.column(0) != Catch::Approx(start[0]));
    CHECK(r.model().params[1] == start[1]);
    const auto after = r.model().params;
    r.drag(770, 570, 0, 0); // HI CUT and MIX RATIO
    r.drag(480, 460, -155, -50);
    CHECK(r.column(2) < after[2]);
    CHECK(r.column(5) > after[5]);
    CHECK(r.model().params[0] == after[0]);
    CHECK(r.model().params[1] == after[1]);
}

TEST_CASE("STOCK touch review at panel resolution", "[.][touch-gallery]")
{
    gui::render::OffscreenRenderer renderer;
    std::string error;
    REQUIRE(renderer.open(800, 480, APP_SOURCE_DIR "/resources/atlas", error));
    renderer.setDamageTracking(false);
    for (auto type : stock)
    {
        Rack r;
        platform::shared::MemorySurface surface({800, 480});
        r.host.router().values().set("ui.theme", 0, 2);
        r.shell.state().skin = gui::theme::Skin::DriftOS;
        REQUIRE(r.host.frame(surface, r.now));
        r.open(type);
        const auto capture = [&](const char* suffix)
        {
            const auto pixels = renderer.draw(r.dl);
            REQUIRE(pixels.size() == 800 * 480);
            const auto name = std::string(APP_ARTIFACT_DIR "/stock-") + std::string(r.view().effect) + suffix + ".ppm";
            auto* file = std::fopen(name.c_str(), "wb");
            REQUIRE(file);
            std::fprintf(file, "P6\n800 480\n255\n");
            for (auto pixel : pixels)
            {
                const unsigned char rgb[]{static_cast<unsigned char>(pixel >> 16),
                                          static_cast<unsigned char>(pixel >> 8), static_cast<unsigned char>(pixel)};
                std::fwrite(rgb, 1, 3, file);
            }
            REQUIRE(std::fclose(file) == 0);
        };
        capture("");
        const bool fader = type == Type::ParametricEq2 || type == Type::MultiModeFilter;
        const bool left = type == Type::LoFi || type == Type::Compressor;
        const bool up = type == Type::Reverb || type == Type::Compressor;
        const auto y = fader ? 578.f : 448.f;
        r.touch(Phase::Down, 258, y);
        r.touch(Phase::Move, left ? 100 : 436, y + (fader ? 0 : up ? -60 : 74));
        r.draw();
        capture("-drag");
    }
}
