// The header FX key and HOME's MASTER key open different buses in the same DEVICE CHAIN screen.
#include "app/GuiHost.h"
#include "domain/FxEdits.h"
#include "edit/CommandBus.h"
#include "gui/render/OffscreenRenderer.h"
#include "gui/screens/effects/FxView.h"
#include "gui/screens/mixer/MixerView.h"
#include "gui/theme/Theme.h"
#include "model/Project.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>

namespace
{
using base::FxSlot;
using model::EffectType;

struct Bench
{
    edit::CommandBus bus;
    app::GuiHost host{bus, nullptr, ""};
    gui::DrawList dl;
    double now = 1000;

    Bench()
    {
        // Two devices on each bus, one of them past the bus's first place.
        REQUIRE(domain::selectFxType(bus, static_cast<int>(FxSlot::Send), 0, 0, EffectType::Reverb));
        REQUIRE(domain::selectFxType(bus, static_cast<int>(FxSlot::Send2), 0, 0, EffectType::SendDelay));
        REQUIRE(domain::selectFxType(bus, static_cast<int>(FxSlot::Master), 0, 0, EffectType::Compressor));
        REQUIRE(domain::selectFxType(bus, static_cast<int>(FxSlot::Master3), 0, 0, EffectType::Limiter));
    }
    gui::Shell& shell() { return host.shell(); }
    void draw()
    {
        now += 300;
        dl.clear();
        shell().frame(dl, now);
    }
    void tapBus(FxSlot slot)
    {
        // Native panel pixels at the centres of the header FX and bottom MASTER keys.
        const bool send = base::isFxSend(slot);
        const int px = send ? 688 : 506;
        const int py = send ? 57 : 378;
        host.touch({hal::TouchEvent::Kind::Down, px, py}, ++now);
        host.touch({hal::TouchEvent::Kind::Up, px, py}, ++now);
        draw();
    }
    bool drew(std::string_view text) const
    {
        return std::ranges::any_of(dl.commands(), [&](const auto& c) {
            return c.op == gui::DrawCmd::Op::Text && dl.textOf(c) == text;
        });
    }
    std::string_view nameOf(FxSlot slot)
    {
        const auto* v = shell().viewAs<gui::screens::FxSlotsView>("fx.slots");
        REQUIRE(v != nullptr);
        const auto& s = v->slots[static_cast<std::size_t>(slot)];
        return s.name.empty() ? s.effect : s.name;
    }
    void openMixer()
    {
        REQUIRE(shell().open("mixer"));
        draw();
    }
    void setSkin(gui::theme::Skin skin)
    {
        const float pref = skin == gui::theme::Skin::Classic ? 3.0f : (skin == gui::theme::Skin::DriftOS ? 2.0f : 0.0f);
        host.router().values().set("ui.theme", 0, pref);
        shell().state().skin = skin;
    }
};
} // namespace

TEST_CASE("The header FX key opens the SEND device chain, with every send place", "[app][mixer-chain]")
{
    Bench b;
    b.openMixer();
    b.tapBus(FxSlot::Send);
    REQUIRE(b.shell().current().id == "mixer.busFx");
    CHECK(b.shell().current().title == "DEVICE CHAIN");
    CHECK(base::effectScope(b.shell().state().rackSlot) == base::FxScope::Send);
    CHECK(b.drew(b.nameOf(FxSlot::Send)));
    CHECK(b.drew(b.nameOf(FxSlot::Send2))); // the old one-slot page could not show SEND 2 – 4
    CHECK(b.drew("D1 SEND A"));        // the selected track's send amount, as on TRACK MENU's chain
    b.shell().back();
    b.draw();
    CHECK(b.shell().current().id == "home");
}

TEST_CASE("The MASTER key opens the MASTER device chain", "[app][mixer-chain]")
{
    Bench b;
    b.openMixer();
    b.tapBus(FxSlot::Master);
    REQUIRE(b.shell().current().id == "mixer.busFx");
    CHECK(base::effectScope(b.shell().state().rackSlot) == base::FxScope::Master);
    CHECK(b.drew(b.nameOf(FxSlot::Master)));
    CHECK(b.drew(b.nameOf(FxSlot::Master3)));
    CHECK_FALSE(b.drew("D1 SEND A"));
}

TEST_CASE("a later send device opens from MIXER's chain and its effect list edits that place", "[app][mixer-chain]")
{
    Bench b;
    b.openMixer();
    b.tapBus(FxSlot::Send);
    REQUIRE(b.shell().current().id == "mixer.busFx");
    b.shell().state().rackSlot = FxSlot::Send2; // as a tap on the device does (test_device_rack covers the taps)
    REQUIRE(b.shell().open("fx.select"));
    b.draw();
    CHECK(b.drew("DEVICE 2 \xC2\xB7 SEND A")); // the picker is for SEND's second device, not the bus's first place
}

TEST_CASE("a device chain opened from MIXER keeps its place after a pop back from the effect list",
          "[app][mixer-chain]")
{
    Bench b;
    b.openMixer();
    b.tapBus(FxSlot::Master);
    REQUIRE(b.shell().current().id == "mixer.busFx");
    b.shell().state().rackSlot = FxSlot::Master3;
    REQUIRE(b.shell().open("fx.select"));
    b.draw();
    b.shell().back(); // closes the picker
    b.draw();
    CHECK(b.shell().current().id == "mixer.busFx");
    CHECK(b.shell().state().rackSlot == FxSlot::Master3);
}

TEST_CASE("The mixer names a bus chain whose first place is empty", "[app][mixer-chain]")
{
    Bench b;
    REQUIRE(domain::selectFxType(b.bus, static_cast<int>(FxSlot::Send), 0, 0, EffectType::Off));
    b.openMixer();
    const auto* v = b.shell().viewAs<gui::screens::MixerView>("mixer");
    REQUIRE(v != nullptr);
    CHECK(v->sendFx != "NONE"); // SEND 2's delay still runs on the send bus
    CHECK(v->masterFx != "NONE");
}

TEST_CASE("The mixer names and opens the device that runs first after a move", "[app][mixer-chain][bus-order]")
{
    const auto [first, second] = GENERATE(table<FxSlot, FxSlot>(
        {{FxSlot::Send, FxSlot::Send2}, {FxSlot::Master, FxSlot::Master3}}));
    CAPTURE(static_cast<int>(first));
    Bench b;
    b.openMixer();
    const auto row = [&] {
        const auto* v = b.shell().viewAs<gui::screens::MixerView>("mixer");
        REQUIRE(v != nullptr);
        return std::string(base::isFxSend(first) ? v->sendFx : v->masterFx);
    };
    REQUIRE(row() == b.nameOf(first));
    REQUIRE(b.host.router().command({"fx.moveDevice", static_cast<int>(first), 1}));
    b.draw();
    CHECK(row() == b.nameOf(second));
    b.tapBus(first);
    REQUIRE(b.shell().current().id == "mixer.busFx");
    CHECK(b.shell().state().rackSlot == second);
    REQUIRE(b.shell().open("fx.select"));
    b.draw();
    CHECK(b.drew(base::isFxSend(first) ? "DEVICE 1 \xC2\xB7 SEND A" : "DEVICE 1 \xC2\xB7 MASTER"));
}

// For a person to judge (hidden: `tests_app '[mixer-chain-gallery]'`): MIXER's SEND and MASTER chains in each skin,
// written as <artifacts>/mixer-chain-<bus>-<skin>.ppm (800 × 480).
TEST_CASE("MIXER's SEND and MASTER chains in every skin", "[.][mixer-chain-gallery]")
{
    gui::render::OffscreenRenderer r;
    std::string err;
    REQUIRE(r.open(800, 480, std::string(APP_SOURCE_DIR) + "/resources/atlas", err));
    r.setDamageTracking(false);
    const auto save = [&](const gui::DrawList& dl, const std::string& name) {
        const auto px = r.draw(dl);
        REQUIRE(px.size() == 800u * 480u);
        const std::string path = std::string(APP_ARTIFACT_DIR) + "/" + name + ".ppm";
        std::FILE* f = std::fopen(path.c_str(), "wb");
        REQUIRE(f != nullptr);
        std::fprintf(f, "P6\n800 480\n255\n");
        for (const auto p : px)
        {
            const unsigned char rgb[3] = {static_cast<unsigned char>(p >> 16), static_cast<unsigned char>(p >> 8),
                                          static_cast<unsigned char>(p)};
            std::fwrite(rgb, 1, 3, f);
        }
        std::fclose(f);
    };
    using gui::theme::Skin;
    const std::pair<Skin, std::string> skins[] = {
        {Skin::Classic, "classic"}, {Skin::Dark, "dark"}, {Skin::DriftOS, "driftos"}, {Skin::Light, "light"}};
    for (const auto& [skin, name] : skins)
        for (const auto slot : {FxSlot::Send, FxSlot::Master})
        {
            Bench b;
            b.setSkin(skin);
            b.openMixer();
            b.tapBus(slot);
            b.draw();
            b.draw();
            save(b.dl, (base::isFxSend(slot) ? "mixer-chain-send-" : "mixer-chain-master-") + name);
        }
}
