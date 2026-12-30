#include "engine/afs/AnalogFilterSlot.h"
#include "engine/mix/OutputRouterStage.h"
#include "engine/taps/TrackTap.h"
#include "base/FxSlot.h"
#include "dsp/GainLaw.h"
#include "engine/mix/Xfader.h"
#include "engine/mix/TrackSlot.h"

#include <catch_amalgamated.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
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

TEST_CASE("DriftMix channel EQ shapes only its own output and returns to exact unity", "[driftmix][dj-eq]")
{
    FourDecks mix;
    mix.b.activeTracks = 3;
    mix.b.cueCapture = 1;
    constexpr double hz[] = {40, 1000, 12000};
    constexpr int n = base::kBlockFrames;
    for (std::size_t band = 0; band < 3; ++band)
    {
        for (float db : {6.0f, -6.0f, 0.0f})
        {
            CAPTURE(band, db);
            auto strip = mix.mixer.strip(0, 0);
            strip.eq[band] = db;
            mix.mixer.setStrip(0, 0, strip, 0);
            double in = 0, out = 0;
            const auto phaseStep = 6.28318530718 * hz[band] / base::kEngineRate;
            bool dryCue = true, isolated = true, stereo = true, exact = true;
            for (int b = 0; b < 80; ++b)
            {
                float signal[n];
                auto& track = mix.b.track[0];
                auto& other = mix.b.track[1];
                for (int i = 0; i < n; ++i)
                {
                    signal[i] = static_cast<float>(0.05 * std::sin(phaseStep * (b * n + i)));
                    track.l[i] = signal[i];
                    track.r[i] = -signal[i];
                    other.l[i] = other.r[i] = 0.125f;
                }
                mix.mixer.processTracks(mix.b, mix.hooks);
                for (int i = 0; i < n; ++i)
                {
                    dryCue &= mix.b.cueTap[0].l[i] == signal[i] && mix.b.cueTap[0].r[i] == -signal[i];
                    isolated &= other.l[i] == 0.125f && other.r[i] == 0.125f;
                    stereo &= track.l[i] == -track.r[i];
                    if (b < 40)
                        continue;
                    exact &= track.l[i] == signal[i];
                    in += static_cast<double>(signal[i] * signal[i]);
                    out += static_cast<double>(track.l[i] * track.l[i]);
                }
            }
            CHECK(dryCue);
            CHECK(isolated);
            CHECK(stereo);
            if (db == 0)
                CHECK(exact);
            else
                CHECK(std::abs(10.0 * std::log10(out / in) - static_cast<double>(db)) < 0.5);
        }
    }
}

TEST_CASE("DriftMix DJ EQ eases each click and abrupt reversals all the way to flat", "[driftmix][dj-eq]")
{
    FourDecks mix;
    mix.b.activeTracks = 1;
    constexpr double hz[] = {40, 1000, 12000};
    constexpr int n = base::kBlockFrames;
    auto& out = mix.b.track[0];
    for (std::size_t band = 0; band < 3; ++band)
    {
        const double step = 6.283185307179586 * hz[band] / base::kEngineRate;
        double previous = 0;
        int frame = 0;
        for (float db : {0.5f, -0.5f, 0.0f, 15.0f, -15.0f, 0.0f})
        {
            CAPTURE(band, db);
            auto strip = mix.mixer.strip(0, 0);
            strip.eq[band] = db;
            mix.mixer.setStrip(0, 0, strip, 0);
            const bool small = std::abs(previous) < 1 && std::abs(db) < 1;
            double jump = 0;
            bool finite = true, exact = true;
            for (int b = 0; b < 18; ++b)
            {
                // Quadrature stereo gives a constant magnitude at any fixed gain, regardless of phase.
                for (int i = 0; i < n; ++i, ++frame)
                {
                    out.l[i] = static_cast<float>(0.05 * std::sin(frame * step));
                    out.r[i] = static_cast<float>(0.05 * std::cos(frame * step));
                }
                const auto input = out;
                mix.mixer.processTracks(mix.b, mix.hooks);
                for (int i = 0; i < n; ++i)
                {
                    const double level = 20 * std::log10(std::hypot(double(out.l[i]), double(out.r[i])) / 0.05);
                    finite &= std::isfinite(level);
                    jump = std::max(jump, std::abs(level - previous));
                    previous = level;
                    if (db == 0 && b >= 7)
                        exact &= out.l[i] == input.l[i] && out.r[i] == input.r[i];
                }
            }
            CHECK(finite);
            CHECK(jump < (small ? 0.006 : 0.16));
            CHECK(std::abs(previous - static_cast<double>(db)) < 0.12);
            CHECK(exact);
        }
    }
}

TEST_CASE("DriftMix moves two EQ bands together exactly like consecutive stereo filters", "[driftmix][dj-eq]")
{
    using Svf = dsp::strip::Svf;
    using Block = std::array<float, base::kBlockFrames>;
    Svf low, mid;
    low.design(Svf::LowShelf, base::kEngineRate, 200, 0.7071, 0);
    mid.design(Svf::Bell, base::kEngineRate, 1000, 1, 0);
    Svf a = low, b = mid;
    for (int turn = 0; turn < 100; ++turn)
    {
        const int n = turn % 2 == 0 ? base::kBlockFrames : dsp::strip::kSub;
        Svf endLow, endMid;
        endLow.design(Svf::LowShelf, base::kEngineRate, 200, 0.7071, (turn % 61 - 30) * 0.5);
        endMid.design(Svf::Bell, base::kEngineRate, 1000, 1, ((turn * 13) % 61 - 30) * 0.5);
        Block l {}, r {};
        for (int i = 0; i < n; ++i)
        {
            l[i] = static_cast<float>(0.05 * std::sin(0.13 * i + turn));
            r[i] = static_cast<float>(0.03 * std::cos(0.07 * i - turn));
        }
        auto refL = l, refR = r;
        low.glideTo(endLow, refL.data(), refR.data(), n);
        mid.glideTo(endMid, refL.data(), refR.data(), n);
        Svf::processPair<Svf::Ramp::Glide>(a, b, Svf::Planar{l.data(), r.data()}, n, endLow, endMid);
        CHECK(l == refL);
        CHECK(r == refR);
    }
}

TEST_CASE("DriftMix isolates extreme insert samples before they can poison channel EQ", "[driftmix][dj-eq]")
{
    struct Fault final : engine::mix::BusInsert
    {
        bool bad = false;
        void process(float* left, float* right) noexcept override
        {
            for (int i = 0; i < base::kBlockFrames; ++i)
                left[i] = bad ? (i % 2 ? 1.0f : -1.0f) * std::numeric_limits<float>::max() : 0.0f;
            right[0] = bad ? std::numeric_limits<float>::quiet_NaN() : 0.0f;
            right[1] = bad ? std::numeric_limits<float>::infinity() : 0.0f;
        }
    } fault, silence;
    FourDecks mix, reference;
    for (auto* rig : {&mix, &reference})
    {
        auto strip = rig->mixer.strip(0, 0);
        strip.eq = {15, 15, 15};
        rig->mixer.setStrip(0, 0, strip, 0);
        rig->b.cueCapture = 1;
        rig->run(12);
    }
    fault.bad = true;
    mix.hooks.insert[0] = &fault;
    reference.hooks.insert[0] = &silence;
    for (int block = 0; block < 10; ++block)
    {
        mix.run(1);
        reference.run(1);
        mix.hooks.insert[0] = reference.hooks.insert[0] = nullptr;
        REQUIRE(mix.mixer.invalidSamples()[0] == base::kBlockFrames + 2);
        CHECK(mix.mixer.invalidSamples()[1] == 0);
        CHECK(mix.b.cueTap[0].l[0] == 1.0f / 64);
        for (int i = 0; i < base::kBlockFrames; ++i)
        {
            REQUIRE(mix.b.track[0].l[i] == reference.b.track[0].l[i]);
            REQUIRE(mix.b.track[0].r[i] == reference.b.track[0].r[i]);
            REQUIRE(mix.b.mainBus.l[i] == reference.b.mainBus.l[i]);
        }
    }
    CHECK(mix.b.track[0].l[0] > 1.0f / 64);
}

TEST_CASE("DriftMix exchanges a live EQ glide only between playable decks", "[driftmix][dj-eq]")
{
    FourDecks mix, reference;
    auto strip = mix.mixer.strip(0, 0);
    strip.eq = {12, -8, 5};
    for (auto* rig : {&mix, &reference})
    {
        rig->mixer.setStrip(0, 0, strip, 0);
        rig->run(2);
    }
    mix.mixer.exchangeTracks(0, 0, base::kLineTrack, true);
    REQUIRE(mix.mixer.strip(0, 0) == strip);
    mix.mixer.exchangeTracks(0, 0, 3, true);
    REQUIRE(mix.mixer.strip(0, 3) == strip);
    for (int block = 0; block < 8; ++block)
    {
        reference.run(1);
        mix.b.activeTracks = base::kDeckMask;
        std::fill_n(mix.b.track[3].l, base::kBlockFrames, 1.0f / 64);
        std::fill_n(mix.b.track[3].r, base::kBlockFrames, -1.0f / 64);
        mix.mixer.processTracks(mix.b, mix.hooks);
        for (int i = 0; i < base::kBlockFrames; ++i)
            REQUIRE(mix.b.track[3].l[i] == reference.b.track[0].l[i]);
    }
}

TEST_CASE("DriftMix drops EQ history when all strips go idle", "[driftmix][dj-eq]")
{
    FourDecks mix;
    auto strip = mix.mixer.strip(0, 0);
    strip.eq = {12, -6, 6};
    mix.mixer.setStrip(0, 0, strip, 0);
    mix.run(12);
    mix.b.activeTracks = 0;
    mix.mixer.beginTracks(mix.b);
    REQUIRE(mix.mixer.finishSilentTracks());
    mix.b.activeTracks = 1;
    mix.b.track[0].clear();
    mix.mixer.processTracks(mix.b, mix.hooks);
    for (int i = 0; i < base::kBlockFrames; ++i)
    {
        CHECK(mix.b.track[0].l[i] == 0);
        CHECK(mix.b.track[0].r[i] == 0);
    }
}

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

TEST_CASE("DriftMix direct outputs follow the exact main fade across reversals and silent strips", "[driftmix][bus-order]")
{
    FourDecks mix;
    constexpr int frames = base::kBlockFrames;
    constexpr float step = 1.0f / engine::mix::Mixer::kMainFadeFrames;
    std::array<float, base::kDecks> gain;
    gain.fill(1.0f);
    mix.mixer.prepare(base::kEngineRate, frames);
    // Exercise all 16 routing masks twice, dropping two strips during the second pass.
    for (int block = 0; block < 192; ++block)
    {
        // Reverse midway, then hold each routing through a full fade and a settled block.
        const unsigned direct = static_cast<unsigned>(block / 6 % 16) ^ (block % 6 == 1 ? 15u : 0u);
        mix.mixer.setMainExcluded(direct);
        mix.b.activeTracks = block >= 96 && block % 6 == 1 ? 0x5u : base::kDeckMask;
        for (int t = 0; t < base::kDecks; ++t)
        {
            auto& input = mix.b.track[static_cast<std::size_t>(t)];
            for (int i = 0; i < frames; ++i)
            {
                input.l[i] = static_cast<float>(i + 7 * t - 37) / 91.0f;
                input.r[i] = static_cast<float>(11 * t - i + 9) / 83.0f;
            }
        }
        mix.mixer.processTracks(mix.b, mix.hooks);
        engine::StereoBlock expected {};
        for (int t = 0; t < base::kDecks; ++t)
        {
            const auto index = static_cast<std::size_t>(t);
            const float target = (direct & (1u << t)) ? 0.0f : 1.0f;
            float& g = gain[index];
            if ((mix.b.activeTracks & (1u << t)) == 0)
            {
                g = target;
                continue;
            }
            const auto& post = mix.b.track[index];
            for (int i = 0; i < frames; ++i)
            {
                g = target > g ? std::min(target, g + step) : std::max(target, g - step);
                expected.l[i] += post.l[i] * g;
                expected.r[i] += post.r[i] * g;
            }
        }
        CAPTURE(block, direct);
        REQUIRE(std::memcmp(expected.l, mix.b.mainBus.l, sizeof expected.l) == 0);
        REQUIRE(std::memcmp(expected.r, mix.b.mainBus.r, sizeof expected.r) == 0);
    }
}

TEST_CASE("DriftMix send B matches the scalar mix across ramps, steady levels and silent decks", "[driftmix][send-b]")
{
    FourDecks mix;
    constexpr int frames = base::kBlockFrames;
    std::array<float, base::kDecks> gains {};
    // Each level ramps for one block then holds. Offset the other decks to mix both paths.
    for (int block = 0; block < 260; ++block)
    {
        CAPTURE(block);
        mix.b.activeTracks = block % 17 == 0 ? 0u : block % 7 == 0 ? 5u : base::kDeckMask;
        for (int t = 0; t < base::kDecks; ++t)
        {
            auto strip = mix.mixer.strip(0, t);
            strip.sendB = static_cast<std::uint8_t>(((block + t) / 2 + t * 31) % 128);
            strip.volume = static_cast<std::uint8_t>(91 + 5 * t);
            mix.mixer.setStrip(0, t, strip, 0);
            auto& in = mix.b.track[static_cast<std::size_t>(t)];
            for (int i = 0; i < frames; ++i)
            {
                in.l[i] = static_cast<float>((i * 13 + t * 3) % 53 - 26) / 67.0f;
                in.r[i] = static_cast<float>((i * 7 + t * 19) % 41 - 20) / 37.0f;
            }
        }
        mix.mixer.processTracks(mix.b, mix.hooks);
        engine::StereoBlock expected {};
        bool active = false;
        for (int t = 0; t < base::kDecks; ++t)
        {
            const auto index = static_cast<std::size_t>(t);
            const auto& post = mix.b.track[index];
            const float target = dsp::GainLaw::gain(mix.mixer.strip(0, t).sendB) * 0.5f;
            float gain = gains[index];
            gains[index] = target;
            if ((mix.b.activeTracks & (1u << t)) == 0 || (target == 0 && gain == 0))
                continue;
            active = true;
            const float step = (target - gain) / frames;
            for (int i = 0; i < frames; ++i)
            {
                gain += step;
                expected.l[i] += post.l[i] * gain;
                expected.r[i] += post.r[i] * gain;
            }
        }
        REQUIRE(mix.b.sendBActive == active);
        if (active)
        {
            REQUIRE(std::memcmp(expected.l, mix.b.sendBBus.l, sizeof expected.l) == 0);
            REQUIRE(std::memcmp(expected.r, mix.b.sendBBus.r, sizeof expected.r) == 0);
        }
    }
}

TEST_CASE("DriftMix sums stereo returns on the right side of master FX and keeps both taps", "[driftmix][bus-order]")
{
    using engine::mix::GlobalParam;
    for (bool serial : {false, true})
    {
        FourDecks mix;
        ReturnProbe a, b, master;
        a.gain = 0.375f;
        b.gain = -0.5f;
        master.gain = 0.625f;
        mix.hooks.masterFx = &master;
        auto strip = mix.mixer.strip(0, 0);
        strip.send = 93;
        strip.sendB = 119;
        mix.mixer.setStrip(0, 0, strip, 0);
        mix.mixer.setGlobal(GlobalParam::SendIntoMaster, serial ? 1.0f : 0.0f);
        mix.mixer.prepare(base::kEngineRate, base::kBlockFrames);
        mix.b.activeTracks = 1;
        for (int mask : {1, 2, 3, 0})
        {
            CAPTURE(serial, mask);
            mix.hooks.sendFx = (mask & 1) ? &a : nullptr;
            mix.hooks.sendBFx = (mask & 2) ? &b : nullptr;
            for (int i = 0; i < base::kBlockFrames; ++i)
            {
                mix.b.track[0].l[i] = static_cast<float>(i - 31) / 59.0f;
                mix.b.track[0].r[i] = static_cast<float>(19 - i) / 83.0f;
            }
            mix.mixer.processTracks(mix.b, mix.hooks);
            mix.mixer.processSend(mix.b, mix.hooks);
            const auto wet = mix.mixer.sendReturn();
            auto dry = mix.b.mainBus;
            engine::StereoBlock expected {};
            const auto sum = [&](float& main, float fx) {
                if (! serial)
                    main *= master.gain;
                const float combined = mask ? main + fx : main;
                return serial ? combined * master.gain : combined;
            };
            for (int i = 0; i < base::kBlockFrames; ++i)
            {
                expected.l[i] = sum(dry.l[i], wet.l[i]);
                expected.r[i] = sum(dry.r[i], wet.r[i]);
            }
            mix.mixer.processMaster(mix.b, mix.hooks);
            const auto same = [](const engine::StereoBlock& x, const engine::StereoBlock& y) {
                return std::memcmp(x.l, y.l, sizeof x.l) == 0 && std::memcmp(x.r, y.r, sizeof x.r) == 0;
            };
            CHECK(same(expected, mix.b.master));
            CHECK(same(dry, mix.b.mainBus));
            CHECK(same(wet, mix.mixer.sendReturn()));
        }
        CHECK(master.calls == 4);
    }
}

TEST_CASE("DriftMix crossfades moving returns around one master FX call per block", "[driftmix][bus-order]")
{
    using engine::mix::GainRamp;
    using engine::mix::GlobalParam;
    constexpr int frames = base::kBlockFrames;
    constexpr int fade = static_cast<int>(base::kEngineRate / 100);
    FourDecks mix;
    ReturnProbe a, b, master;
    a.gain = 0.375f;
    b.gain = -0.5f;
    master.gain = 0.625f;
    mix.hooks.sendFx = &a;
    mix.hooks.sendBFx = &b;
    mix.hooks.masterFx = &master;
    mix.b.activeTracks = 1;
    auto strip = mix.mixer.strip(0, 0);
    strip.send = 93;
    strip.sendB = 119;
    mix.mixer.setStrip(0, 0, strip, 0);
    mix.mixer.setGlobal(GlobalParam::SendIntoMaster, 0);
    mix.mixer.setGlobal(GlobalParam::SendReturnVolume, 100);
    mix.mixer.setGlobal(GlobalParam::SendBReturnVolume, 100);
    mix.mixer.prepare(base::kEngineRate, frames);

    GainRamp route, levelA, levelB;
    route.reset(0);
    levelA.reset(1);
    levelB.reset(1);
    for (int block = 0; block < 16; ++block)
    {
        CAPTURE(block);
        // Reverse the route mid-fade, then let it settle. Move both returns at different sample offsets.
        const float serial = block < 3 || block >= 8 ? 1.0f : 0.0f;
        // Hold the last settings long enough to check both in-place and separate steady gain paths.
        const int volA = (std::min(block, 10) * 37) % 128, volB = 127 - volA;
        mix.mixer.setGlobal(GlobalParam::SendIntoMaster, serial, 7);
        mix.mixer.setGlobal(GlobalParam::SendReturnVolume, static_cast<float>(volA), 63);
        mix.mixer.setGlobal(GlobalParam::SendBReturnVolume, static_cast<float>(volB), 19);
        route.setTarget<fade>(serial, 7);
        levelA.setTarget(dsp::GainLaw::gain(volA), 63);
        levelB.setTarget(dsp::GainLaw::gain(volB), 19);
        float split[frames], gainA[frames], gainB[frames];
        route.fill(split, frames);
        levelA.fill(gainA, frames);
        levelB.fill(gainB, frames);
        for (int i = 0; i < frames; ++i)
        {
            mix.b.track[0].l[i] = static_cast<float>(i - 31) / 83.0f;
            mix.b.track[0].r[i] = static_cast<float>(19 - i) / 127.0f;
        }
        mix.mixer.processTracks(mix.b, mix.hooks);
        const auto dry = mix.b.mainBus, sendA = mix.b.sendBus, sendB = mix.b.sendBBus;
        engine::StereoBlock expected {}, wet {};
        for (int i = 0; i < frames; ++i)
        {
            wet.l[i] = sendA.l[i] * a.gain * gainA[i] + sendB.l[i] * b.gain * gainB[i];
            wet.r[i] = sendA.r[i] * a.gain * gainA[i] + sendB.r[i] * b.gain * gainB[i];
            const auto sum = [&](float main, float fx) {
                return (main + fx * split[i]) * master.gain + fx * (1.0f - split[i]);
            };
            expected.l[i] = sum(dry.l[i], wet.l[i]);
            expected.r[i] = sum(dry.r[i], wet.r[i]);
        }
        mix.mixer.processSend(mix.b, mix.hooks);
        mix.mixer.processMaster(mix.b, mix.hooks);
        REQUIRE(master.calls == block + 1);
        REQUIRE(std::memcmp(expected.l, mix.b.master.l, sizeof expected.l) == 0);
        REQUIRE(std::memcmp(expected.r, mix.b.master.r, sizeof expected.r) == 0);
        REQUIRE(std::memcmp(wet.l, mix.mixer.sendReturn().l, sizeof wet.l) == 0);
        REQUIRE(std::memcmp(wet.r, mix.mixer.sendReturn().r, sizeof wet.r) == 0);
    }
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

TEST_CASE("DriftMix Link Cue stays on headphones with all four decks live", "[driftmix]")
{
    using namespace engine::mix;
    FourDecks mix;
    engine::AudioTopology topology;
    topology.outputs = 31; // four stereo outs and PHONES
    mix.outputs.setTopology(topology);
    REQUIRE(mix.outputs.set(RoutingParam::AssignMode, mix.scene, 1));
    auto& hp = mix.outputs.headphones();
    LinkCue::Packet packet;
    packet.fill({0.5f, -0.25f});
    mix.run();
    REQUIRE(hp.beginCue({0, base::CueInput::Link}) == 0);
    REQUIRE(hp.linkCue().push(packet));
    REQUIRE(hp.linkCue().push(packet));
    mix.run(4);
    CHECK(mix.outputs.phonesTap(0)[0] == 0.5f * hp.level());
    CHECK(mix.outputs.phonesTap(1)[0] == -0.25f * hp.level());
    REQUIRE(hp.linkCue().push(packet));
    hp.beginCue({0, base::CueInput::Link, 50});
    mix.run(4);
    CHECK(mix.outputs.phonesTap(0)[0] == (0.5f + 10.0f / 64) * 0.5f * hp.level());
    CHECK(mix.outputs.phonesTap(1)[0] == (-0.25f - 10.0f / 64) * 0.5f * hp.level());
    REQUIRE(hp.linkCue().push(packet));
    hp.beginCue({0, base::CueInput::Link, base::CueSelection::kSplit});
    mix.run(4);
    CHECK(mix.outputs.phonesTap(0)[0] == 0.125f * hp.level());
    CHECK(mix.outputs.phonesTap(1)[0] == 0);
    CHECK(mix.b.master.l[0] == 10.0f / 64);
    CHECK(mix.b.master.r[0] == -10.0f / 64);
    const auto& out = mix.outputs.outputs().ch;
    for (unsigned t = 0; t < base::kDecks; ++t)
    {
        const auto level = static_cast<float>(t + 1) / 64;
        CHECK(out[t * 2][0] == level);
        CHECK(out[t * 2 + 1][0] == -level);
    }
    hp.linkCue().flush();
    mix.run(2);
    CHECK(mix.outputs.phonesTap(0)[0] == 0);
    CHECK(mix.outputs.phonesTap(1)[0] == 0);
}

TEST_CASE("DriftMix Link Cue converts the preview rate, bounds backlog and recovers from loss", "[driftmix]")
{
    using engine::mix::LinkCue;
    LinkCue cue;
    LinkCue::Packet packet{};
    std::array<float, base::kBlockFrames> l{}, r{};
    const auto read = [&](bool selected = true)
    {
        l.fill(0);
        r.fill(0);
        cue.mix(l.data(), r.data(), selected);
    };
    cue.prepare(44100);
    for (unsigned i = 0; i < packet.size(); ++i)
        packet[i] = {static_cast<float>(i) / 512, 0};
    REQUIRE(cue.push(packet));
    read();
    CHECK(l.back() == 0);
    REQUIRE(cue.push(packet));
    read();
    read();
    CHECK(std::abs(l.front() - (64.0f * 48000 / 44100 / 512)) < 0.00001f);
    for (int i = 0; i < 12; ++i)
        read();
    CHECK(l.front() == 0);
    CHECK(l.back() == 0);
    packet.fill({0.125f, 0.5f});
    REQUIRE(cue.push(packet));
    read();
    CHECK(r.back() == 0);
    REQUIRE(cue.push(packet));
    read();
    CHECK(r.back() == 0.5f);
    read(false);
    CHECK(r.back() == 0);
    read();
    CHECK(r.front() == 0);
    cue.prepare(48000);
    for (int i = 0; i < 6; ++i)
    {
        packet.fill({static_cast<float>(i) / 8, 0});
        REQUIRE(cue.push(packet));
    }
    CHECK_FALSE(cue.push(packet));
    read();
    CHECK(l.back() == 0.5f); // resumed at latest packet pair
    cue.flush();
    packet.fill({-0.125f, 0});
    REQUIRE(cue.push(packet));
    REQUIRE(cue.push(packet));
    read();
    CHECK(l.back() == 0);
    read();
    CHECK(l.back() == -0.125f);
}

TEST_CASE("DriftMix Link Cue keeps time across repeated ring wraps and uneven packet arrivals", "[driftmix]")
{
    using engine::mix::LinkCue;
    LinkCue cue;
    cue.prepare(44100);
    LinkCue::Packet packet;
    packet.fill({0.25f, -0.125f});
    std::array<float, base::kBlockFrames> l{}, r{};
    // Every 7 ms, with up to 2 ms late delivery. Check every frame across one minute of engine time.
    int next = 0;
    bool lost = false, full = false;
    for (int frame = 0; frame < 60 * 44100; frame += base::kBlockFrames)
    {
        while (frame * 1000LL >= (7 * next + next % 3) * 44100LL)
        {
            full |= ! cue.push(packet);
            ++next;
        }
        l.fill(0);
        r.fill(0);
        cue.mix(l.data(), r.data(), true);
        if (frame > 1024)
            for (std::size_t i = 0; i < l.size(); ++i)
                lost |= l[i] != 0.25f || r[i] != -0.125f;
    }
    CHECK_FALSE(full);
    CHECK_FALSE(lost);
}

TEST_CASE("DriftMix line swap feeds just its physical output pair, even with all songs idle", "[driftmix]")
{
    FourDecks mix;
    engine::mix::TrackSlots slots;
    slots.attach(nullptr, nullptr, &mix.mixer);
    std::array<float, base::kBlockFrames> l {}, r {};
    l.fill(0.25f);
    r.fill(-0.125f);
    mix.b.inputs[0] = l.data();
    mix.b.inputs[1] = r.data();
    REQUIRE(mix.outputs.set(engine::mix::RoutingParam::AssignMode, mix.scene, 1));
    for (int deck = 1; deck <= 4; ++deck)
    {
        const unsigned bit = 1u << (deck - 1);
        mix.b.line.route = static_cast<std::uint8_t>(deck);
        slots.setKeepAlive(bit);
        for (int n = 0; n < 10; ++n)
        {
            slots.process(mix.b, mix.hooks, true);
            mix.mixer.processSend(mix.b, mix.hooks);
            mix.mixer.processMaster(mix.b, mix.hooks);
            mix.outputs.process(mix.b, mix.mixer);
            mix.b.previousLine = deck;
        }
        CHECK(mix.b.activeTracks == bit);
        const auto& ch = mix.outputs.outputs().ch;
        for (int c = 0; c < 8; ++c)
        {
            const auto* channel = ch[static_cast<std::size_t>(c)];
            const float expected = c / 2 + 1 != deck ? 0 : c % 2 ? r[0] : l[0];
            CHECK((channel ? channel[0] : 0.0f) == expected);
        }
    }
}

TEST_CASE("DriftMix line fifth strip follows its inserts and mute before the master", "[driftmix]")
{
    FourDecks mix;
    ReturnProbe input, master;
    input.gain = 0.5f;
    master.gain = 0.75f;
    mix.hooks.insert[base::kLineTrack] = &input;
    mix.hooks.masterFx = &master;
    std::array<float, base::kBlockFrames> l {}, r {};
    l.fill(0.25f);
    r.fill(-0.125f);
    mix.b.inputs[0] = l.data();
    mix.b.inputs[1] = r.data();
    mix.run();
    CHECK(input.calls == 0);
    mix.b.line.route = base::LineInput::kThru;
    mix.run(1);
    mix.b.previousLine = mix.b.line.route;
    mix.run(2);
    CHECK(input.calls == 3);
    CHECK(input.input == l[0]);
    constexpr float decks = 10.0f / 64;
    CHECK(master.input == decks + 0.5f * l[0]);
    CHECK(mix.b.master.l[0] == 0.75f * (decks + 0.5f * l[0]));
    CHECK(mix.b.master.r[0] == 0.75f * (-decks + 0.5f * r[0]));
    mix.b.line.mute = true;
    mix.run(2);
    CHECK(master.input == decks);
    mix.b.line = {};
    mix.run(1);
    mix.b.previousLine = 0;
    const int before = input.calls;
    mix.run();
    CHECK(input.calls == before);
    CHECK(master.input == decks);
}

TEST_CASE("DriftMix filter sends only the chosen post-fader decks and returns once", "[driftmix][afs]")
{
    using namespace engine;
    FourDecks mix;
    afs::AnalogFilterSlot filter;
    std::array<float, kBlockFrames> l {}, r {};
    l.fill(0.25f);
    r.fill(-0.125f);
    filter.prepare(base::kEngineRate);
    ReturnProbe xy;
    const auto play = [&](int blocks) {
        for (int n = 0; n < blocks; ++n)
        {
            mix.hooks = {};
            mix.hooks.xyFx = &xy;
            filter.beginBlock(true, l.data(), r.data());
            filter.wrapHooks(mix.hooks, mix.mixer);
            mix.b.cueCapture = base::kDeckMask;
            mix.run(1);
            filter.processMaster(mix.b);
            filter.endBlock();
        }
    };
    for (unsigned mask : {5u, 3u, 6u, 7u, 9u, 10u, 12u, 11u, 13u, 14u, 15u})
    {
        CAPTURE(mask);
        filter.setConfig({.active = true, .deckGroup = mask});
        play(10);
        REQUIRE(filter.deckGroup() == mask);
        float selected = 0;
        for (int t = 0; t < base::kDecks; ++t)
        {
            const auto level = static_cast<float>(t + 1) / 64;
            if ((mask >> t) & 1u)
                selected += level;
            CHECK(mix.b.cueTap[static_cast<std::size_t>(t)].l[0] == level);
        }
        CHECK(filter.loop().sendL()[0] == selected);
        CHECK(filter.loop().sendR()[0] == -selected);
        CHECK(mix.b.master.l[0] == 10.0f / 64 - selected + l[0]);
        CHECK(mix.b.master.r[0] == -10.0f / 64 + selected + r[0]);
        CHECK(xy.input == mix.b.master.l[0]);
    }
    // A track XY effect can take the complete return, never one member of a physical sum.
    mix.mixer.setXyTracks(1);
    play(1);
    CHECK(xy.input == 0.0f);
    mix.mixer.setXyTracks(base::kDeckMask);
    play(1);
    CHECK(xy.input == l[0]);
    mix.mixer.setXyTracks(0);
    auto strip = mix.mixer.strip(0, 1);
    strip.volume = 0;
    mix.mixer.setStrip(0, 1, strip, 0);
    play(10);
    CHECK(filter.loop().sendL()[0] == 8.0f / 64);
    CHECK(mix.b.cueTap[1].l[0] == 2.0f / 64);
    filter.setConfig({.active = false, .deckGroup = 15});
    play(10);
    CHECK(mix.b.master.l[0] == 8.0f / 64);
    filter.setConfig({.active = true, .track = 2, .postFx = true});
    play(10);
    CHECK(filter.loop().sendL()[0] == 3.0f / 64);
    CHECK(mix.b.master.l[0] == 5.0f / 64 + l[0]);
}
