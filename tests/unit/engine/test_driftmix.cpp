#include "engine/mix/OutputRouterStage.h"
#include "engine/taps/TrackTap.h"
#include "base/FxSlot.h"
#include "engine/mix/Xfader.h"

#include <catch_amalgamated.hpp>
#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
struct ReturnProbe final : engine::mix::BusInsert
{
    int calls = 0;
    float input = 0;
    float gain = 1;
    void process(float* l, float* r) noexcept override
    {
        ++calls;
        input = l[0];
        for (int i = 0; i < base::kBlockFrames; ++i)
        {
            l[i] *= gain;
            r[i] *= gain;
        }
    }
};

struct FourDecks
{
    engine::mix::Mixer mixer;
    engine::mix::Hooks hooks;
    engine::BlockBuffers b;
    engine::mix::OutputRouterStage outputs;
    const base::Scope scene = base::Scope::ofScene(base::SceneIndex{0});
    FourDecks()
    {
        outputs.prepare(base::kEngineRate);
        engine::AudioTopology topology;
        topology.outputs = 15;
        outputs.setTopology(topology);
    }
    void run(int blocks = 8)
    {
        for (int n = 0; n < blocks; ++n)
        {
            // Include stale audio in all unused slots to expose a bad mask or bus loop.
            b.activeTracks = 0xffffu;
            int t = 0;
            for (auto& block : b.track)
            {
                const float level = static_cast<float>(++t) / 64;
                std::fill_n(block.l, base::kBlockFrames, level);
                std::fill_n(block.r, base::kBlockFrames, -level);
            }
            mixer.process(b, hooks);
            outputs.process(b, mixer);
        }
    }
};
} // namespace

TEST_CASE("DriftMix isolates the four decks on physical pairs and switches back to the master", "[driftmix]")
{
    using engine::mix::RoutingParam;
    FourDecks mix;
    ReturnProbe master;
    master.gain = 0.5f;
    mix.hooks.masterFx = &master;
    mix.run();
    REQUIRE(mix.mixer.stripOutputMask() == base::kDeckMask);
    const auto& out = mix.outputs.outputs().ch;
    REQUIRE(out[0]);
    CHECK(out[0][0] == 5.0f / 64);
    REQUIRE(mix.outputs.set(RoutingParam::AssignMode, mix.scene, 1));
    mix.run();
    mix.outputs.exchangeTracks(0, 0, 3, true);
    mix.run();
    for (int t = 0; t < base::kDecks; ++t)
    {
        const auto ch = static_cast<std::size_t>(2 * t);
        REQUIRE(out[ch]);
        REQUIRE(out[ch + 1]);
        const auto level = static_cast<float>(t + 1) / 64;
        CHECK(out[ch][0] == level);
        CHECK(out[ch + 1][0] == -level);
    }
    CHECK(mix.b.master.l[0] == 5.0f / 64);
    REQUIRE(mix.outputs.set(RoutingParam::AssignMode, mix.scene, 0));
    mix.run();
    REQUIRE(out[0]);
    CHECK(out[0][0] == 5.0f / 64);
    for (std::size_t c = 2; c < 8; ++c)
        CHECK((! out[c] || out[c][0] == 0));
}

TEST_CASE("DriftMix sends have independent input, gain, off state and tails", "[driftmix]")
{
    using engine::mix::GlobalParam;
    FourDecks mix;
    ReturnProbe a, b;
    b.gain = 2;
    mix.hooks.sendFx = &a;
    mix.hooks.sendBFx = &b;
    auto strip = mix.mixer.strip(0, 0);
    strip.send = 100;
    mix.mixer.setStrip(0, 0, strip, 0);
    strip.send = 0;
    strip.sendB = 100;
    mix.mixer.setStrip(0, 1, strip, 0);
    mix.run();
    REQUIRE(a.input == 1.0f / 128);
    REQUIRE(b.input == 2.0f / 128);
    CHECK(mix.b.master.l[0] == 25.0f / 128);
    mix.mixer.setGlobal(GlobalParam::SendBReturnVolume, 0);
    mix.run();
    CHECK(mix.b.master.l[0] == 21.0f / 128);
    mix.mixer.setGlobal(GlobalParam::SendBReturnVolume, 100);
    mix.hooks.sendFx = nullptr;
    mix.run();
    CHECK(mix.b.master.l[0] == 24.0f / 128);
    const int calls = b.calls;
    mix.b.activeTracks = 0;
    mix.mixer.process(mix.b, mix.hooks);
    CHECK(b.calls == calls + 1);
    CHECK(b.input == 0);
    CHECK(mix.b.master.l[0] == 0);
    mix.hooks.sendBFx = nullptr;
    mix.run();
    CHECK(mix.b.master.l[0] == 10.0f / 64);
}

TEST_CASE("DriftMix keeps DriftNet stereo deck and bus offsets and silences spare rows", "[driftmix]")
{
    FourDecks mix;
    mix.run();
    auto tap = std::make_unique<engine::TrackTap>();
    tap->activate(true, true);
    tap->capture(mix.b.track, 0xffffu, nullptr, {mix.b.master.l, mix.b.master.r});
    const auto* frame = tap->peek(0);
    REQUIRE(frame);
    for (int t = 0; t < base::kDecks; ++t)
    {
        CHECK(frame->row(2 * t)[0] == static_cast<float>(t + 1) / 64);
        CHECK(frame->row(2 * t + 1)[0] == -static_cast<float>(t + 1) / 64);
    }
    for (int i = 2 * base::kDecks; i < 32; ++i)
        CHECK_FALSE(frame->has(i));
    CHECK(frame->row(32)[0] == 10.0f / 64);
    CHECK(frame->row(33)[0] == -10.0f / 64);
}

TEST_CASE("DriftMix headphone PFL blends and splits against the master in external mode", "[driftmix]")
{
    using namespace engine::mix;
    HeadphoneRouter hp;
    hp.setMode(AssignMode::EightChannel);
    hp.setLevel(100);
    hp.prepare(base::kEngineRate);
    MonitorBuses bus;
    engine::BlockBuffers audio;
    OutputBuffers out;
    const float* master[2] = {audio.master.l, audio.master.r};
    std::fill_n(audio.master.l, base::kBlockFrames, 0.5f);
    std::fill_n(audio.master.r, base::kBlockFrames, 0.25f);
    std::fill_n(audio.cueTap[2].l, base::kBlockFrames, 0.125f);
    std::fill_n(audio.cueTap[2].r, base::kBlockFrames, 0.0625f);
    bus.pads = {audio.cueTap.data(), base::kDeckMask};
    auto& result = audio.track[0];
    const auto listen = [&](base::CueSelection cue, float l, float r) {
        for (int i = 0; i < 4; ++i)
        {
            CHECK((hp.beginCue(cue) & ~base::kDeckMask) == 0);
            hp.process(out, master, bus, result.l, result.r);
        }
        CHECK(result.l[0] == l * hp.level());
        CHECK(result.r[0] == r * hp.level());
    };
    listen({}, 0.5f, 0.25f);
    listen({0xf004}, 0.125f, 0.0625f);
    listen({4, base::CueInput::Off, 50}, 0.3125f, 0.15625f);
    listen({4, base::CueInput::Off, base::CueSelection::kSplit}, 0.09375f, 0.375f);
    // Clearing PFL with SPLIT still selected must return stereo, with no discontinuity.
    hp.beginCue({0, base::CueInput::Off, base::CueSelection::kSplit});
    hp.process(out, master, bus, result.l, result.r);
    CHECK(result.l[0] == 0.09375f * hp.level());
    CHECK(result.r[0] == 0.375f * hp.level());
    listen({0, base::CueInput::Off, base::CueSelection::kSplit}, 0.5f, 0.25f);
    listen({4, base::CueInput::Off, 100}, 0.5f, 0.25f);
    listen({}, 0.5f, 0.25f);
}

TEST_CASE("DriftMix crossfader starts centered and pairs adjacent decks", "[driftmix]")
{
    using namespace engine::mix;
    Xfader xf;
    xf.prepare(base::kEngineRate);
    xf.onField(XfField::Engage, 1);
    for (int side = -1; side <= 1; ++side)
    {
        if (side >= 0)
            xf.onField(XfField::Pos, static_cast<float>(side));
        xf.beginBlock(0, 0, {}, 4);
        for (int t = 0; t < base::kDecks; ++t)
            CHECK(xf.gain(t) == ((side < 0 || t / 2 == side) ? 1.0f : 0.0f));
    }
    xf.onField(XfField::Curve, 1);
    xf.onField(XfField::Pos, 0.5f);
    CHECK(std::abs(xf.gain(0) - 0.70710678f) < 1e-5f);
    for (int t = 1; t < base::kDecks; ++t)
        CHECK(xf.gain(t) == xf.gain(0));
    xf.onField(XfField::Curve, 2);
    xf.onField(XfField::Pos, 0.05f);
    CHECK(xf.gain(2) == 1.0f);
    xf.onField(XfField::Pos, 0.0f);
    CHECK(xf.gain(1) == 1.0f);
    CHECK(xf.gain(2) == 0.0f);
    CHECK(xf.gain(3) == 0.0f);
    xf.setGroups(0, 1, 0b1010);
    xf.beginBlock(0, 1, {}, 4);
    CHECK(xf.gain(1) == 0.0f);
    CHECK(xf.gain(2) == 1.0f);
    xf.beginBlock(0, 0, {}, 4);
    CHECK(xf.gain(1) == 1.0f);
    CHECK(xf.gain(2) == 0.0f);
}
