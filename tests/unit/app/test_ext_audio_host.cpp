// app/ExtAudioHost: AUDIO INTERFACE's options (INTERNAL, the other devices, the saved one when absent), the choice
// running as a secondary in the engine's BridgeSet (EngineHost::process walks it every period), unplug notices, and the
// USB input mask from the project's THRU tracks (plan §8.2, §8.5). A fake AudioSystem and clock; no hardware.
#include "app/EngineHost.h"
#include "app/ExtAudioHost.h"
#include "app/GuiHost.h"
#include "gui/screens/utility/SettingsList.h"
#include "app/SettingsValues.h"
#include "app/UiRouter.h"
#include "app/views/Areas.h"
#include "edit/CommandBus.h"
#include "engine/Topology.h"
#include "gui/screens/sampling/SamplingView.h"
#include "hal/DdjAudio.h"
#include "model/InputCodes.h"
#include "model/Project.h"

#include <catch_amalgamated.hpp>

#include <array>
#include <cmath>
#include <filesystem>
#include <vector>

namespace
{
struct FakeSystem;

struct FakeDevice final : hal::AudioDevice
{
    FakeDevice(FakeSystem& s, const hal::AudioRequest& rq);
    const hal::AudioDeviceInfo& info() const noexcept override { return info_; }
    const hal::AudioFormat& format() const noexcept override { return format_; }
    std::span<const hal::ChannelInfo> inputs() const noexcept override { return {}; }
    std::span<const hal::ChannelInfo> outputs() const noexcept override { return {}; }
    base::Result<void> start(hal::AudioCallback& cb) override;
    void stop() override;
    hal::AudioStats stats() const noexcept override { return {}; }
    bool lost() const noexcept override;

    FakeSystem& sys;
    hal::AudioDeviceInfo info_;
    hal::AudioFormat format_;
};

struct FakeSystem final : hal::AudioSystem
{
    std::vector<hal::AudioDeviceInfo> devices;
    std::uint64_t changes = 0;
    int opens = 0;
    bool failOpen = false, streamFault = false;
    hal::AudioCallback* sink = nullptr;

    FakeSystem()
    {
        hal::AudioDeviceInfo m;
        m.id = "alsa:default";
        m.name = "System default";
        m.kind = hal::AudioDeviceKind::System;
        m.layouts.push_back({44100.0, 2, 2, {hal::SampleFormat::S16}});
        hal::AudioDeviceInfo f;
        f.id = "null";
        f.kind = hal::AudioDeviceKind::File;
        devices = {m, f};
    }
    std::vector<hal::AudioDeviceInfo> list() override { return devices; }
    base::Result<std::unique_ptr<hal::AudioDevice>> open(const hal::AudioRequest& rq) override
    {
        ++opens;
        if (failOpen)
            return base::Error {"DDJ audio interface busy", "held by another driver"};
        return std::unique_ptr<hal::AudioDevice>(std::make_unique<FakeDevice>(*this, rq));
    }
    std::uint64_t changeCount() noexcept override { return changes; }
    bool present(const std::string& id) const
    {
        return std::any_of(devices.begin(), devices.end(), [&](const auto& d) { return d.id == id; });
    }
    void plug()
    {
        hal::AudioDeviceInfo d;
        d.id = "usb:AudioFuse|1c75:af02";
        d.name = "AudioFuse";
        d.kind = hal::AudioDeviceKind::Usb;
        d.layouts.push_back({44100.0, 4, 4, {hal::SampleFormat::S24_3LE}});
        devices.push_back(d);
        ++changes;
    }
    void unplug()
    {
        devices.pop_back();
        ++changes;
    }
};

FakeDevice::FakeDevice(FakeSystem& s, const hal::AudioRequest& rq) : sys(s)
{
    info_.id = rq.id;
    format_.rate = rq.rate;
    format_.periodFrames = rq.id == hal::kDdj1000AudioId ? 96 : rq.periodFrames;
    format_.periods = rq.id == hal::kDdj1000AudioId ? 5 : rq.periods;
    format_.inputChannels = rq.inputChannels < 0 ? 4 : rq.inputChannels;
    format_.outputChannels = rq.outputChannels < 0 ? 4 : rq.outputChannels;
}
base::Result<void> FakeDevice::start(hal::AudioCallback& cb)
{
    cb.prepare(format_);
    if (info_.id == hal::kDdj1000AudioId)
        sys.sink = &cb;
    return {};
}
void FakeDevice::stop()
{
    if (info_.id == hal::kDdj1000AudioId)
        sys.sink = nullptr;
}
bool FakeDevice::lost() const noexcept
{
    return sys.streamFault || ! sys.present(info_.id);
}

struct Rig
{
    FakeSystem sys;
    app::EngineHost engine {2, 0, 44100.0};
    app::SettingsValues settings;
    edit::CommandBus bus;
    std::int64_t nowNs = 1'000'000'000;
    double nowMs = 0;
    std::vector<std::string> notices;
    std::unique_ptr<app::ExtAudioHost> host;
    std::array<std::vector<float>, 2> out {std::vector<float>(256), std::vector<float>(256)};
    std::uint64_t period = 0;

    Rig()
    {
        host = std::make_unique<app::ExtAudioHost>(sys, engine, settings, &bus, audio::MasterInfo {}, "alsa:default",
                                                   [this] { return nowNs; });
        host->setNotice([this](const std::string& t) { notices.push_back(t); });
    }
    // One UI frame 200 ms later, and a few master periods of the engine's device callback.
    void step()
    {
        nowMs += 200;
        nowNs += 200'000'000;
        host->frame(nowMs);
        std::array<float*, 2> ptrs {out[0].data(), out[1].data()};
        for (int i = 0; i < 4; ++i)
        {
            hal::AudioIO io;
            io.outputs = ptrs;
            io.frames = 256;
            io.periodIndex = period++;
            io.wakeNs = nowNs;
            engine.process(io);
        }
    }
    // Frames until the chosen interface runs (past the device manager's start-up and plug-in settle; at most 6 s).
    void untilRunning()
    {
        for (int i = 0; i < 30; ++i)
        {
            if (const auto st = host->status(); st && st->state == audio::DeviceState::Running)
                return;
            step();
        }
    }
};
} // namespace

TEST_CASE("ExtAudioHost: AUDIO INTERFACE choices, running as a secondary, unplug")
{
    Rig r;
    r.step();
    CHECK(r.host->choices().empty()); // the master and the file devices are not interfaces
    CHECK(r.host->chosen().empty());
    CHECK_FALSE(r.host->status());
    const auto idle = r.host->bridges().masterPeriods();
    CHECK(idle == 4); // the engine walks the set every period

    r.sys.plug();
    r.step();
    auto c = r.host->choices();
    REQUIRE(c.size() == 1);
    CHECK(c[0].label == "AudioFuse");
    CHECK(c[0].connected);
    CHECK_FALSE(r.host->select(2));
    CHECK(r.host->select(1));
    CHECK(r.settings.text("audio.interface") == "usb:AudioFuse|1c75:af02");
    r.untilRunning();
    CHECK(r.sys.opens == 1);
    auto st = r.host->status();
    REQUIRE(st);
    CHECK(st->state == audio::DeviceState::Running);
    CHECK(st->outputs == 4);
    CHECK(std::find(r.notices.begin(), r.notices.end(), "Running: usb:AudioFuse|1c75:af02") != r.notices.end());
    // USB ROUTING: the default map of a 4-channel interface; extra inputs as ranges.
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4");
    r.host->setExtraInputs(0b10111);
    r.step();
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4 \xC2\xB7 IN 1-3, 5");
    r.host->setExtraInputs(0);

    // Unplugged: a notice, the saved choice stays and is offered as NOT CONNECTED.
    r.sys.unplug();
    for (int i = 0; i < 4; ++i)
        r.step();
    CHECK(std::find(r.notices.begin(), r.notices.end(), "Disconnected: usb:AudioFuse|1c75:af02") != r.notices.end());
    c = r.host->choices();
    REQUIRE(c.size() == 1);
    CHECK_FALSE(c[0].connected);
    CHECK(c[0].label == "AudioFuse (NOT CONNECTED)");
    CHECK(r.host->routingText().empty());
    CHECK(r.host->select(0));
    CHECK(r.host->chosen().empty());
    r.step();
    CHECK(r.host->choices().empty());
}

TEST_CASE("ExtAudioHost: UTILITY output map changes reach a running USB interface from the selector")
{
    Rig r;
    r.step();
    r.sys.plug();
    r.step();
    REQUIRE(r.host->select(1));
    r.untilRunning();
    gui::screens::utility::forgetUtilityFocus();
    app::AppContext context;
    context.settings = &r.settings;
    context.extAudio = r.host.get();
    app::GuiHost gui(r.bus, &r.engine, "", {}, context);
    auto& shell = gui.shell();
    shell.state().reduceMotion = true;
    using Kind = hal::ControlEvent::Kind;
    using hal::Control;
    double now = 1000;
    const auto push = [&] {
        gui.control({Kind::Press, Control::SelectorPush}, ++now);
        gui.control({Kind::Release, Control::SelectorPush}, ++now);
    };
    REQUIRE(shell.open("utility.audio"));
    gui.control({Kind::Turn, Control::Selector, 1}, ++now);
    push();
    REQUIRE(shell.current().id == "utility.audioDevice");
    gui.control({Kind::Turn, Control::Selector, 2}, ++now);
    push();
    REQUIRE(shell.current().id == "utility.outputMap");
    push();
    gui.control({Kind::Turn, Control::Selector, 1}, ++now);
    r.step();
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4");
    push();
    r.step();
    CHECK(r.host->routingText() == "OUT 3-4 1/2 \xC2\xB7 MAIN 3/4");
    CHECK(r.sys.opens == 1);
}

TEST_CASE("ExtAudioHost: the selector rejects a reordered device list before the next utility refresh")
{
    Rig r;
    r.sys.plug();
    r.sys.plug();
    r.sys.devices.back().id = "usb:second";
    r.step();
    gui::screens::utility::forgetUtilityFocus();
    app::AppContext context;
    context.settings = &r.settings;
    context.extAudio = r.host.get();
    app::GuiHost gui(r.bus, &r.engine, "", {}, context);
    gui.shell().state().reduceMotion = true;
    using Kind = hal::ControlEvent::Kind;
    using hal::Control;
    double now = 1000;
    const auto push = [&] {
        gui.control({Kind::Press, Control::SelectorPush}, ++now);
        gui.control({Kind::Release, Control::SelectorPush}, ++now);
    };
    REQUIRE(gui.shell().open("utility.audioDevice"));
    push();
    gui.control({Kind::Turn, Control::Selector, 1}, ++now);
    std::swap(r.sys.devices[2], r.sys.devices[3]);
    ++r.sys.changes;
    r.step();
    push();
    CHECK(r.host->chosen().empty());
    CHECK(r.host->outputScope() == 0);
    push();
    gui.control({Kind::Turn, Control::Selector, 2}, ++now);
    push();
    CHECK(r.host->chosen() == "usb:AudioFuse|1c75:af02");
}

TEST_CASE("ExtAudioHost: saved output pairs follow the chosen USB interface and change without a reopen")
{
    Rig r;
    r.step();
    r.sys.plug();
    r.step();
    REQUIRE(r.host->select(1));
    r.untilRunning();
    const auto first = r.host->outputScope();
    REQUIRE(first > 0);
    REQUIRE(r.sys.opens == 1);
    r.settings.set("audio.out.main", first, 2);
    r.settings.set("audio.out.assign34", first, 1);
    r.step();
    CHECK(r.host->routingText() == "OUT 3-4 1/2 \xC2\xB7 MAIN 3/4");
    CHECK(r.sys.opens == 1);
    r.settings.set("audio.out.assign34", first, 0);
    r.step();
    CHECK(r.host->routingText() == "MAIN 3/4");
    CHECK(r.sys.opens == 1);
    r.sys.plug();
    r.sys.devices.back().id = "usb:second";
    r.step();
    REQUIRE(r.host->select(2));
    CHECK(r.host->outputScope() != first);
    r.step();
    r.untilRunning();
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4");
    REQUIRE(r.host->select(1));
    CHECK(r.host->outputScope() == first);
    r.step();
    r.untilRunning();
    CHECK(r.host->routingText() == "MAIN 3/4");
}

TEST_CASE("ExtAudioHost: INTERNAL at startup, recalling the saved map only after choosing the interface")
{
    const auto folder = std::filesystem::path(APP_ARTIFACT_DIR) / "app" / "usb-output-map";
    std::filesystem::create_directories(folder);
    const auto file = folder / "settings.txt";
    std::filesystem::remove(file);
    for (const bool reopening : {false, true})
    {
        Rig r;
        r.settings = app::SettingsValues(file);
        r.host.reset();
        r.host = std::make_unique<app::ExtAudioHost>(r.sys, r.engine, r.settings, &r.bus, audio::MasterInfo {},
                                                       "alsa:default", [&r] { return r.nowNs; });
        r.sys.plug();
        r.step();
        REQUIRE(r.host->chosen().empty());
        REQUIRE(r.sys.opens == 0);
        REQUIRE(r.host->select(1));
        if (! reopening)
            r.settings.set("audio.out.assign34", r.host->outputScope(), 0);
        r.untilRunning();
        REQUIRE(r.host->routingText() == "MAIN 1/2");
    }
}

TEST_CASE("ExtAudioHost: the USB inputs the project's THRU tracks use")
{
    model::Project p;
    CHECK(app::ExtAudioHost::usbInputsOf(p) == 0);
    p.scenes[0].tracks[3].type = model::TrackType::Thru;
    p.scenes[0].tracks[3].inputSource = model::input::kCodeUsbFirst + 3; // USB 3/4
    p.scenes[2].tracks[0].type = model::TrackType::Thru;
    p.scenes[2].tracks[0].inputSource = model::input::kCodeUsbFirst + 3 * 4 + 2; // USB 10 (mono)
    p.scenes[1].tracks[0].inputSource = model::input::kCodeUsbFirst; // not a THRU track: ignored
    CHECK(app::ExtAudioHost::usbInputsOf(p) == ((1u << 2) | (1u << 3) | (1u << 9)));
}

TEST_CASE("ExtAudioHost: the sampler's SOURCE is routed without a THRU track (SAMPLING, LIVE SAMPLING, INPUT BPM)")
{
    CHECK(app::ExtAudioHost::usbInputsOf(model::input::kCodeLine) == 0);
    CHECK(app::ExtAudioHost::usbInputsOf(model::input::kCodeSpecial) == 0); // RESAMPLE
    CHECK(app::ExtAudioHost::usbInputsOf(model::input::kCodeUsbFirst + 3) == 0b1100); // USB 3/4

    Rig r;
    app::AppContext context;
    context.bus = &r.bus;
    context.engine = &r.engine;
    context.extAudio = r.host.get();
    app::UiRouter router;
    app::registerTrackArea(router, context);
    r.sys.plug();
    r.step();
    REQUIRE(r.host->select(1));
    r.untilRunning();
    REQUIRE(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4"); // no THRU track: no input
    REQUIRE(router.command({"sampling.set", gui::screens::kSmpSource, model::input::kCodeUsbFirst + 3}));
    router.frame(r.nowMs);
    r.step();
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4 \xC2\xB7 IN 3-4");
    REQUIRE(router.command({"sampling.set", gui::screens::kSmpSource, model::input::kCodeLine}));
    router.frame(r.nowMs);
    r.step();
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4");

    // LIVE SAMPLING: each track's own live input, while the screen is open.
    REQUIRE(router.command({"live.source", 5, model::input::kCodeUsbFirst + 1})); // USB 1
    REQUIRE(router.command({"live.source", 6, model::input::kCodeUsbFirst + 5})); // USB 4
    router.frame(r.nowMs);
    r.step();
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4"); // closed: none
    REQUIRE(router.command({"live.screen", 1}));
    router.frame(r.nowMs);
    r.step();
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4 \xC2\xB7 IN 1, 4");
    REQUIRE(router.command({"live.screen", 0}));
    router.frame(r.nowMs);
    r.step();
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 OUT 3-4 3/4");
}

TEST_CASE("ExtAudioHost: the app always starts on INTERNAL; the interface is chosen again by hand")
{
    Rig r;
    r.sys.plug();
    r.host.reset();
    r.settings.setText("audio.interface", "usb:AudioFuse|1c75:af02"); // chosen in the last session
    r.host = std::make_unique<app::ExtAudioHost>(r.sys, r.engine, r.settings, &r.bus, audio::MasterInfo {},
                                                 "alsa:default", [&r] { return r.nowNs; });
    CHECK(r.host->chosen().empty());
    CHECK(r.settings.text("audio.interface").empty());
    for (int i = 0; i < 30; ++i) // 6 s: nothing opens on its own
        r.step();
    CHECK(r.sys.opens == 0);
    REQUIRE(r.host->select(1)); // the user's switch: opens at once
    r.step();
    CHECK(r.sys.opens == 1);
}

TEST_CASE("ExtAudioHost: select the DDJ from DJ SETTINGS and keep the output pairs fixed", "[driftmix][ddj-audio]")
{
    Rig r;
    r.sys.plug();
    auto& ddj = r.sys.devices.back();
    ddj.id = hal::kDdj1000AudioId;
    ddj.layouts.front().inputChannels = 0;
    r.step();
    gui::screens::utility::forgetUtilityFocus();
    app::AppContext context;
    context.settings = &r.settings;
    context.extAudio = r.host.get();
    app::GuiHost gui(r.bus, &r.engine, "", {}, context);
    auto& shell = gui.shell();
    shell.state().reduceMotion = true;
    using Kind = hal::ControlEvent::Kind;
    using hal::Control;
    double now = 1000;
    const auto push = [&] {
        gui.control({Kind::Press, Control::SelectorPush}, ++now);
        gui.control({Kind::Release, Control::SelectorPush}, ++now);
    };
    REQUIRE(shell.open("utility.audio"));
    gui.control({Kind::Turn, Control::Selector, 1}, ++now);
    push();
    REQUIRE(shell.current().id == "utility.audioDevice");
    push();
    gui.control({Kind::Turn, Control::Selector, 1}, ++now);
    CHECK(r.host->chosen().empty());
    push();
    REQUIRE(r.host->chosen() == hal::kDdj1000AudioId);
    r.untilRunning();
    REQUIRE(r.host->routingText() == "MAIN 1/2 \xC2\xB7 PHONES 3/4");
    CHECK(r.sys.opens == 1);
    gui.control({Kind::Turn, Control::Selector, 2}, ++now);
    push();
    CHECK(shell.current().id == "utility.audioDevice");
    CHECK(r.host->outputScope() == 0);
}

TEST_CASE("ExtAudioHost: DDJ mirrors master and cue without changing another device's map", "[driftmix][ddj-audio]")
{
    Rig r;
    r.step();
    r.sys.plug();
    r.step();
    REQUIRE(r.host->select(1));
    const auto other = r.host->outputScope();
    r.settings.set("audio.out.main", other, 2);
    r.settings.set("audio.out.assign34", other, 0);
    r.untilRunning();
    r.sys.plug();
    auto& ddj = r.sys.devices.back();
    ddj.id = hal::kDdj1000AudioId;
    ddj.layouts.front().inputChannels = 0;
    r.step();
    REQUIRE(r.host->select(2));
    r.step();
    r.untilRunning();
    CHECK(r.host->outputScope() == 0);
    CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 PHONES 3/4");
    CHECK(r.host->status()->inputs == 0);
    REQUIRE(r.host->select(1));
    r.step();
    r.untilRunning();
    CHECK(r.host->outputScope() == other);
    CHECK(r.host->routingText() == "MAIN 3/4");
}

TEST_CASE("ExtAudioHost: DDJ reconnect respects the chosen output and limits failed starts",
          "[driftmix][ddj-audio][ddj-return]")
{
    Rig r;
    r.step();
    const auto plug = [&] {
        r.sys.plug();
        auto& d = r.sys.devices.back();
        d.id = hal::kDdj1000AudioId;
        d.name = "DDJ-1000 USB (TEST)";
        d.layouts.front().inputChannels = 0;
        r.step();
    };
    const auto advance = [&](int steps) {
        for (int i = 0; i < steps; ++i)
            r.step();
    };
    plug();
    REQUIRE(r.host->select(1));
    const auto start = [&] {
        r.untilRunning();
        REQUIRE(r.sys.opens == 1);
        REQUIRE_FALSE(r.host->routingText().empty());
    };
    const auto unplug = [&] {
        start();
        r.sys.unplug();
        r.step();
        CHECK(r.host->chosen() == hal::kDdj1000AudioId);
        CHECK(r.host->routingText().empty());
    };
    SECTION("a failed initial open still needs a deliberate selection")
    {
        r.sys.failOpen = true;
        r.step();
        r.sys.failOpen = false;
        advance(35);
        CHECK(r.host->chosen().empty());
        CHECK(r.sys.opens == 1);
        REQUIRE(r.host->select(1));
        r.untilRunning();
        CHECK(r.sys.opens == 2);
        CHECK_FALSE(r.host->routingText().empty());
    }
    SECTION("a fault with no missing enumeration cannot cycle the device indefinitely")
    {
        start();
        r.sys.streamFault = true;
        advance(120);
        CHECK(r.sys.opens == 4);
        CHECK(r.host->chosen().empty());
        CHECK(r.notices.back().find("INTERNAL") != std::string::npos);
    }
    SECTION("no attempts while absent, a busy first reopen and new slot order")
    {
        unplug();
        advance(60);
        CHECK(r.sys.opens == 1);
        CHECK_FALSE(r.host->status());
        r.sys.plug(); // an unrelated interface must not receive the DDJ feed
        r.step();
        CHECK(r.sys.opens == 1);
        r.sys.failOpen = true;
        plug();
        CHECK(r.sys.opens == 2);
        CHECK(r.host->chosen() == hal::kDdj1000AudioId);
        r.sys.failOpen = false;
        advance(19);
        CHECK(r.sys.opens == 2);
        r.untilRunning();
        CHECK(r.sys.opens == 3);
        CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 PHONES 3/4");
    }
    SECTION("quick replug waits for the previous stream to retire and the hold-off to expire")
    {
        unplug();
        plug();
        advance(18);
        CHECK(r.sys.opens == 1);
        r.untilRunning();
        CHECK(r.sys.opens == 2);
        CHECK(r.host->routingText() == "MAIN 1/2 \xC2\xB7 PHONES 3/4");
    }
    SECTION("separate physical removals during priming do not exhaust the fault budget")
    {
        start();
        for (int cycle = 0; cycle < 5; ++cycle)
        {
            CAPTURE(cycle);
            r.sys.unplug();
            r.step();
            REQUIRE(r.host->chosen() == hal::kDdj1000AudioId);
            plug();
            r.untilRunning();
            CHECK(r.sys.opens == cycle + 2);
            CHECK_FALSE(r.host->routingText().empty());
        }
    }
    SECTION("an explicit switch to INTERNAL cancels the pending reopen")
    {
        unplug();
        REQUIRE(r.host->select(0));
        plug();
        advance(35);
        CHECK(r.host->chosen().empty());
        CHECK(r.sys.opens == 1);
    }
    SECTION("a different interface takes priority even if the DDJ comes back")
    {
        unplug();
        r.sys.plug();
        r.step();
        REQUIRE(r.host->select(1));
        plug();
        advance(35);
        CHECK(r.host->chosen() == "usb:AudioFuse|1c75:af02");
        CHECK(r.sys.opens == 2);
    }
    SECTION("three unsuccessful reopens disarm automatic return")
    {
        unplug();
        r.sys.failOpen = true;
        plug();
        advance(90);
        r.sys.failOpen = false;
        advance(35);
        CHECK(r.sys.opens == 4);
        CHECK(r.host->chosen().empty());
        CHECK(r.notices.back().find("INTERNAL") != std::string::npos);
    }
}

TEST_CASE("ExtAudioHost: each DDJ return ramps master and phones from silence after priming",
          "[driftmix][ddj-audio][ddj-return]")
{
    Rig r;
    r.host->manager().setMaster({44100, 64});
    r.sys.plug();
    auto ddj = r.sys.devices.back();
    ddj.id = hal::kDdj1000AudioId;
    ddj.layouts.front().inputChannels = 0;
    r.sys.devices.back() = ddj;
    r.step();
    REQUIRE(r.host->select(1));
    r.untilRunning();
    REQUIRE(r.sys.sink);
    // Four distinct levels through the real routing, converter and bridge. Device
    // feedback alternates 88/89 frames. Count only frames after the silent prime.
    constexpr std::array levels {0.5f, -0.25f, 0.125f, -0.375f};
    std::array<std::array<float, 64>, 4> sources {};
    std::array<const float*, engine::kOutputChannels> mix {};
    std::array<std::array<float, 96>, 4> usb {};
    std::array<float*, 4> wires {};
    for (int c = 0; c < 4; ++c)
    {
        sources[c].fill(levels[c]);
        mix[c < 2 ? c : 2 * static_cast<int>(engine::OutPort::Phones) + c - 2] = sources[c].data();
        wires[c] = usb[c].data();
    }
    for (int pass = 0; pass < 4; ++pass)
    {
        CAPTURE(pass);
        if (pass)
        {
            r.sys.unplug();
            r.step();
            r.sys.devices.push_back(ddj);
            ++r.sys.changes;
            r.untilRunning();
            REQUIRE(r.host->chosen() == hal::kDdj1000AudioId);
            REQUIRE(r.sys.sink);
        }
        REQUIRE(r.sys.opens == pass + 1);
        const auto start = r.nowNs;
        int rendered = 0, played = 0;
        double error = 0, step = 0, previous = 0;
        bool finite = true, sawFade = false;
        // Unplug partway through the first return. The next one must start from zero.
        const int periods = pass == 1 ? 720 : 1200;
        auto& bridges = r.host->bridges();
        for (int p = 0; p < periods; ++p)
        {
            const int due = (p + 1) * 44100 / 500;
            while (rendered + 64 <= due)
            {
                rendered += 64;
                bridges.beginPeriod(64, r.period++, start + rendered * 1'000'000'000LL / 44100);
                bridges.endPeriod(mix.data(), engine::kOutputChannels, 64);
            }
            r.nowNs = start + (p + 1) * 2'000'000LL;
            r.nowMs += 2;
            const int n = due - p * 44100 / 500;
            r.sys.sink->process({{}, wires, n, static_cast<std::uint64_t>(p), r.nowNs});
            if (p % 50 == 0)
                r.host->frame(r.nowMs);
            const auto state = r.host->status();
            REQUIRE(state);
            const bool primed = state->bridge.playFill > 0;
            sawFade = sawFade || (primed && state->bridge.playbackFadingIn);
            for (int i = 0; i < n; ++i)
            {
                const double u = std::min(1.0, played / 44100.0);
                const double gain = pass == 0 ? std::min(1.0, (played + 1) / 256.0) : u * u * (3 - 2 * u);
                for (int c = 0; c < 4; ++c)
                {
                    const double sample = wires[c][i] / levels[c];
                    finite = finite && std::isfinite(sample);
                    error = std::max(error, std::abs(sample - (primed ? gain : 0.0)));
                }
                const double current = wires[0][i] / levels[0];
                step = std::max(step, std::abs(current - previous));
                previous = current;
                if (primed)
                    ++played;
            }
        }
        CHECK(finite);
        CHECK(sawFade == (pass > 0));
        CHECK(r.host->status()->bridge.playbackFadingIn == (pass == 1));
        CHECK(r.host->status()->bridge.playTarget == 334);
        // Master period, protected bridge, Standard filter and five USB transfers.
        constexpr double expectedMs = (64 + 334 + 8 + 5 * 96) * 1000.0 / 44100.0;
        CHECK(std::abs(r.host->status()->bridge.outputLatencyMs - expectedMs) < 0.0001);
        CHECK(error < 0.0001);
        CHECK(step < (pass ? 0.00005 : 0.004));
        CHECK(r.host->status()->bridge.playDrops == 0);
        CHECK(r.host->status()->bridge.overflows == 0);
        if (pass == 1)
            CHECK((played > 0 && played < 44100));
        else
        {
            CHECK(played > 44100);
            CHECK(std::abs(previous - 1) < 0.0001);
        }
    }
}

TEST_CASE("ExtAudioHost: DDJ keeps master and cue through a late render during clock acquisition",
          "[driftmix][ddj-audio][ddj-stall]")
{
    Rig r;
    r.host->manager().setMaster({44100, 64});
    r.sys.plug();
    auto& ddj = r.sys.devices.back();
    ddj.id = hal::kDdj1000AudioId;
    ddj.layouts.front().inputChannels = 0;
    r.step();
    REQUIRE(r.host->select(1));
    r.untilRunning();
    REQUIRE(r.sys.sink);

    std::array<float, 64> source {};
    source.fill(0.25f);
    std::array<const float*, engine::kOutputChannels> mix {};
    mix.fill(source.data());
    std::array<std::array<float, 96>, 4> usb {};
    std::array<float*, 4> wires {};
    for (int c = 0; c < 4; ++c)
        wires[c] = usb[c].data();

    // USB reports 1000 ppm fast. When the USB timebase itself drifts, the
    // projected master position should veto that seed and retain the acquisition margin.
    // The master renders at 99% load with one 4 ms scheduling stall after priming.
    enum class Startup { Regular, Mismatch, Grouped, Overlap };
    const auto startup = GENERATE(Startup::Regular, Startup::Mismatch, Startup::Grouped, Startup::Overlap);
    const bool overlap = startup == Startup::Overlap;
    const std::int64_t interval = startup == Startup::Mismatch ? 2'001'500 : 2'000'000;
    const auto start = r.nowNs;
    int packet = 0;
    bool continuous = true;
    auto& bridges = r.host->bridges();
    // Hold one completion until the next one arrives. Even though the total
    // frame count is correct, back-to-back callbacks need the phase margin.
    const auto scheduled = [&](std::int64_t index) { return (index + 1) * interval + (overlap ? 1'750'000 : 0); };
    const auto due = [&] {
        const auto time = scheduled(packet + (startup == Startup::Grouped && packet == 100));
        // A 6.9 ms USB stall just after the late master wake. Deferring the
        // preceding transfer here would miss its slot despite a full ring.
        if (overlap && time > 2'119'250'000 && time < 2'126'150'000)
            return std::int64_t {2'126'150'000};
        return time;
    };
    std::int64_t maxDelay = 0;
    hal::AudioIO pending {};
    const auto play = [&](const hal::AudioIO& io) {
        const auto delay = r.nowNs - start - scheduled(static_cast<std::int64_t>(io.periodIndex));
        maxDelay = std::max(maxDelay, delay);
        r.sys.sink->process(io);
        if (io.periodIndex >= 800)
            for (const auto& channel : usb)
                for (int i = 0; i < io.frames; ++i)
                    continuous = continuous && std::abs(channel[i] - 0.25f) < 0.0001f;
    };
    const auto playUntil = [&](std::int64_t end) {
        while (due() <= end)
        {
            const int n = static_cast<int>((packet + 1) * 882882LL / 10000 - packet * 882882LL / 10000);
            r.nowNs = start + due();
            if (pending.frames)
            {
                play(pending);
                pending = {};
            }
            const hal::AudioIO io {{}, wires, n, static_cast<std::uint64_t>(packet), r.nowNs};
            if (r.sys.sink->deferPlayback(n))
                pending = io;
            else
                play(io);
            r.nowMs += 2;
            if (++packet % 50 == 0)
                r.host->frame(r.nowMs);
        }
    };
    std::int64_t done = 0;
    for (int frame = 64; frame <= 3 * 44100; frame += 64)
    {
        std::int64_t wake = frame * 1'000'000'000LL / 44100;
        const std::int64_t stall = overlap ? 2'113'000'000 : 1'869'170'000;
        if (wake > stall && wake < stall + 4'000'000)
            wake = stall + 4'000'000;
        wake = std::max(wake, done);
        playUntil(wake);
        bridges.beginPeriod(64, r.period++, start + wake);
        done = wake + 64 * 990'000'000LL / 44100;
        playUntil(done);
        bridges.endPeriod(mix.data(), engine::kOutputChannels, 64);
    }
    REQUIRE(r.host->status());
    CHECK(r.host->status()->bridge.playDrops == 0);
    CHECK(r.host->status()->bridge.overflows == 0);
    CHECK(maxDelay < 8'000'000);
    const int expected = startup == Startup::Grouped ? 359 : startup == Startup::Mismatch ? 341 : 334;
    CHECK(r.host->status()->bridge.playTarget == expected);
    CHECK(r.host->status()->bridge.extendedFrames == 0);
    CHECK(continuous);
}
