// Steps 8b–13 with the real mixer (FX-012, MIX-023, MIX-031, MIX-050; bus FX never reach a direct output: a reverb-only
// send gives silence on OUT3-4): the assign feed is the strip's post-fader, post-pan block, the send return and the
// Master FX stay in the master, the trim reaches every output but not the resample tap, the input monitor feeds the
// master and the headphones.
#include "unit/engine/RoutingTestUtil.h"

#include "dsp/GainLaw.h"

#include <catch_amalgamated.hpp>

#include <array>

#include <limits>
#include <utility>

using namespace routingtest;
using engine::OutPort;
using engine::mix::RoutingParam;

namespace
{
struct Reverb final : engine::mix::BusInsert // a "reverb": writes its own constant tail into the bus
{
    void process(float* l, float* r) noexcept override
    {
        for (int i = 0; i < kN; ++i)
            l[i] = r[i] = 0.3f;
    }
};
struct Doubler final : engine::mix::BusInsert // a Master FX that changes the master
{
    void process(float* l, float* r) noexcept override
    {
        for (int i = 0; i < kN; ++i)
        {
            l[i] *= 2.0f;
            r[i] *= 2.0f;
        }
    }
};

void assign(ChainRig& c, int track, int index) { c.stage->set(RoutingParam::OutAssign, routingtest::trackScope(0, track), static_cast<float>(index)); }
} // namespace

TEST_CASE("routing.chain: the assign mode fade includes audio produced by XY FX", "[routing][xyfx]")
{
    ChainRig c;
    Reverb tail;
    const auto block = [&] {
        c.stage->process(*c.b, *c.mixer, &tail, 2); // OUT 3-4, with no dry tracks feeding it
        c.stage->output(*c.b);
        const float* const samples = c.port(OutPort::Out34, 0);
        REQUIRE(samples != nullptr);
        return samples;
    };
    REQUIRE(block()[kN - 1] == Catch::Approx(0.3f));
    c.stage->set(RoutingParam::AssignMode, routingtest::sceneScope(0), 1.0f);
    CHECK(block()[kN - 1] < 0.16f); // first half of the fade out
    CHECK(block()[kN - 1] < 0.004f);
    CHECK(block()[0] < 0.004f); // new mode enters from the bottom of the dip
    CHECK(block()[kN - 1] == Catch::Approx(0.3f).margin(0.004f));
}

TEST_CASE("routing.chain: a reverb-only send gives silence on OUT 3-4; Send/Master FX stay in the master (FX-012)",
          "[routing]")
{
    ChainRig c;
    Reverb reverb;
    Doubler doubler;
    c.hooks.sendFx = &reverb;
    c.hooks.masterFx = &doubler;
    engine::mix::StripParams p;
    p.volume = 0; // fader down, send up: the track only reaches the send bus
    p.send = 127;
    c.mixer->setStrip(0, 0, p, 0);
    c.mixer->prepare(44100.0, kN);
    assign(c, 0, 2); // OUT 3-4
    for (int b = 0; b < 6; ++b)
        c.dc(1);
    CHECK(c.peak(OutPort::Out34) == 0.0f);
    CHECK(c.peak(OutPort::Main) > 0.29f); // the return (0.3) is in the master
    // Internal mode keeps the track and return together. A saved assignment cannot split them.
    p.volume = 100;
    c.mixer->setStrip(0, 0, p, 0);
    for (int b = 0; b < 4; ++b)
        c.dc(1);
    CHECK(c.peak(OutPort::Out34) == 0.0f);
    REQUIRE(c.port(OutPort::Main, 0) != nullptr);
    CHECK(c.port(OutPort::Main, 0)[9] == 0.5f * 2.0f + 0.3f);
    // External mode carries deck one dry on its own pair.
    c.stage->set(RoutingParam::AssignMode, sceneScope(0), 1.0f);
    for (int b = 0; b < 5; ++b)
        c.dc(1);
    REQUIRE(c.port(OutPort::Main, 0) != nullptr);
    CHECK(c.port(OutPort::Main, 0)[9] == 0.5f);
    CHECK(c.b->master.l[9] == 0.5f * 2.0f + 0.3f);
}

TEST_CASE("routing.chain: the assign feed is post-pan and post-fader; a muted track feeds nothing (MIX-031)", "[routing]")
{
    ChainRig c;
    engine::mix::StripParams p;
    p.pan = 32;
    p.volume = 50;
    c.mixer->setStrip(0, 3, p, 0);
    c.mixer->prepare(44100.0, kN);
    c.stage->set(RoutingParam::AssignMode, sceneScope(0), 1.0f); // deck four uses OUT 7-8
    for (int b = 0; b < 5; ++b)
        c.dc(1u << 3);
    const float g = dsp::GainLaw::gain(50);
    REQUIRE(c.port(OutPort::Out78, 0) != nullptr);
    CHECK(c.port(OutPort::Out78, 0)[0] == (0.5f * 0.5f) * g); // pan +32: L = 32/64
    CHECK(c.port(OutPort::Out78, 1)[0] == 0.5f * g);
    p.mute = true;
    c.mixer->setStrip(0, 3, p, 0);
    for (int b = 0; b < 3; ++b)
        c.dc(1u << 3);
    CHECK(c.peak(OutPort::Out78) == 0.0f);
}

TEST_CASE("routing.chain: external sends each deck to its pair and internal restores the master",
          "[routing]")
{
    ChainRig c;
    assign(c, 0, 2); // track 1 → OUT 3-4
    for (int b = 0; b < 5; ++b)
        c.dc(0b11); // tracks 1 and 2
    CHECK(c.port(OutPort::Main, 0)[0] == 1.0f); // both in the master (M + 6CH)
    CHECK(c.peak(OutPort::Out34) == 0.0f);
    c.stage->set(RoutingParam::AssignMode, routingtest::sceneScope(0), 1.0f);
    for (int b = 0; b < 5; ++b)
        c.dc(0b11);
    REQUIRE(c.port(OutPort::Out34, 0) != nullptr);
    CHECK(c.port(OutPort::Main, 0)[0] == 0.5f); // only deck one
    CHECK(c.port(OutPort::Out34, 0)[0] == 0.5f);
    c.stage->set(RoutingParam::AssignMode, routingtest::sceneScope(1), 0.0f); // scene 2: not the current scene
    c.dc(0b11);
    CHECK(c.stage->router().mode() == AssignMode::EightChannel);
    c.stage->setScene(1); // a scene switch applies the scene's routing (scene 2 = M + 6CH)
    for (int b = 0; b < 5; ++b)
        c.dc(0b11);
    CHECK(c.stage->router().mode() == AssignMode::MasterPlus6);
    CHECK(c.peak(OutPort::Out34) == 0.0f); // scene 2's track 1 is "--"
}

TEST_CASE("routing.chain: the output trim reaches every output incl. headphones, not the resample tap (MIX-023)",
          "[routing]")
{
    ChainRig c;
    assign(c, 0, 2);
    c.stage->setHeadphoneVolume(127.0f);
    for (int b = 0; b < 5; ++b)
        c.dc(1);
    CHECK(c.port(OutPort::Main, 0) == c.b->master.l); // unity trim: the master itself
    CHECK(c.port(OutPort::Phones, 0)[0] == 0.5f);
    c.stage->setOutputTrim(512.0f);
    for (int b = 0; b < 4; ++b)
        c.dc(1);
    const float t = engine::mix::outputTrimGain(512);
    CHECK(c.port(OutPort::Main, 0)[0] == 0.5f * t);
    CHECK(c.peak(OutPort::Out34) == 0.0f);
    CHECK(c.port(OutPort::Phones, 0)[0] == 0.5f * t);
    CHECK(c.stage->resampleTap(0)[0] == 0.5f);
    CHECK(c.port(OutPort::FilterSend, 0) == nullptr); // silent unless the AFS slot writes it
    c.stage->set(RoutingParam::AssignMode, sceneScope(0), 1.0f);
    for (int b = 0; b < 5; ++b)
        c.dc(2);
    REQUIRE(c.port(OutPort::Out34, 0) != nullptr);
    CHECK(c.port(OutPort::Out34, 0)[0] == 0.5f * t);
}

TEST_CASE("routing.chain: the MAIN pot follows the measured PHONES taper", "[routing]")
{
    ChainRig c;
    assign(c, 0, 2); // OUT 3-4
    c.stage->setHeadphoneVolume(127.0f);
    constexpr std::pair<int, int> measured[] = {
        {0, 0}, {3, 0}, {4, 206}, {20, 300}, {256, 1946}, {512, 6377}, {640, 8636},
        {768, 15171}, {875, 22861}, {1005, 32767}, {1023, 32767},
    };
    for (const auto& [index, gain] : measured)
    {
        INFO("pot position " << index);
        REQUIRE(c.stage->set(RoutingParam::MainKnob, base::Scope::project(), static_cast<float>(index)));
        for (int b = 0; b < 4; ++b)
            c.dc(1);
        const float expected = 0.5f * static_cast<float>(gain) / 32767.0f;
        CHECK(c.peak(OutPort::Phones) == Catch::Approx(expected).margin(1.0e-7));
        CHECK(c.peak(OutPort::Out34) == 0.0f); // internal mode
        CHECK(c.peak(OutPort::Main) == (gain == 0 ? 0.0f : 0.5f));
    }
}

TEST_CASE("routing.chain: the SP16 resample level follows the selected MAIN pair", "[routing][stock-playback]")
{
    ChainRig c;
    c.stage->setStockPlayback(true);
    c.dc(1);
    CHECK(c.stage->resampleTap(0)[0] == 0.25f);
    CHECK(c.port(OutPort::Main, 0)[0] == 0.5f);
    c.stage->set(RoutingParam::AssignMode, routingtest::sceneScope(0), 1.0f);
    // Deck one is always OUT 1-2 in external mode.
    for (int i = 0; i < 6; ++i)
        c.dc(1);
    REQUIRE(c.port(OutPort::Main, 0) != nullptr);
    CHECK(c.stage->resampleTap(0)[0] == 0.5f * c.port(OutPort::Main, 0)[0]);
    c.stage->set(RoutingParam::MainKnob, base::Scope::project(), 0.0f);
    for (int i = 0; i < 3; ++i)
        c.dc(1);
    CHECK(c.stage->resampleTap(0)[0] == 0.0f);
    c.stage->setStockPlayback(false);
    c.dc(1);
    CHECK(c.stage->resampleTap(0) == c.b->master.l);
}

TEST_CASE("routing.chain: absent ports are not rendered; the headphones skip their work without the port", "[routing]")
{
    ChainRig c;
    c.stage->setTopology({0x01, 0, false}); // Main only
    assign(c, 0, 2);
    for (int b = 0; b < 5; ++b)
        c.dc(1);
    CHECK(c.port(OutPort::Out34, 0) == nullptr);
    CHECK(c.port(OutPort::Phones, 0) == nullptr);
    CHECK(c.port(OutPort::Main, 0)[0] == 0.5f);
}

TEST_CASE("routing.chain: an unavailable headphone cue falls back to MAIN and is restored with the port",
          "[routing][djs1000]")
{
    using engine::mix::Cue;
    ChainRig c;
    const auto ports = static_cast<std::uint8_t>(engine::bit(OutPort::Main) | engine::bit(OutPort::Phones));
    const auto cue = GENERATE(Cue::Out34, Cue::Mono4);
    c.stage->setTopology({ports, 0, false});
    c.stage->setHeadphoneVolume(127.0f);
    c.stage->set(RoutingParam::HeadphoneCue, routingtest::sceneScope(0), static_cast<float>(cue));
    for (int b = 0; b < 5; ++b)
        c.dc(1);
    CHECK(c.stage->headphones().audible() == Cue::Master);
    CHECK(c.port(OutPort::Phones, 0)[0] == 0.5f);

    c.stage->setTopology({static_cast<std::uint8_t>(ports | engine::bit(OutPort::Out34)), 0, false});
    for (int b = 0; b < 5; ++b)
        c.dc(1);
    CHECK(c.stage->headphones().audible() == cue);
    CHECK(c.port(OutPort::Phones, 0)[0] == 0.0f);
}

TEST_CASE("routing.chain: the input monitor feeds the master (before the fader) and the headphones (MIX-050)", "[routing]")
{
    ChainRig c;
    engine::StereoBlock in {};
    for (int i = 0; i < kN; ++i)
        in.l[i] = in.r[i] = 0.25f;
    c.b->inputL = in.l;
    c.b->inputR = in.r;
    c.stage->setHeadphoneVolume(127.0f);
    c.stage->set(RoutingParam::Monitor, base::Scope::project(), 1.0f);
    for (int b = 0; b < 4; ++b)
        c.dc(0);
    CHECK(c.port(OutPort::Main, 0)[0] == 0.25f);   // master = the monitor (no track plays)
    CHECK(c.port(OutPort::Phones, 0)[0] == 0.25f); // cue MASTER: once, not twice (the gate is closed)
    c.mixer->setGlobal(engine::mix::GlobalParam::MasterVolume, 50.0f);
    for (int b = 0; b < 4; ++b)
        c.dc(0);
    CHECK(c.port(OutPort::Main, 0)[0] == 0.25f * dsp::GainLaw::gain(50));
    c.stage->set(RoutingParam::HeadphoneCue, routingtest::sceneScope(0), 2.0f); // OUT 3-4 (silent) + the monitor at unity
    for (int b = 0; b < 5; ++b)
        c.dc(0);
    CHECK(c.port(OutPort::Phones, 0)[0] == 0.25f);
    c.stage->set(RoutingParam::MonitorLevel, base::Scope::project(), 0.0f);
    for (int b = 0; b < 4; ++b)
        c.dc(0);
    CHECK(c.port(OutPort::Phones, 0)[0] == 0.0f);
}

TEST_CASE("routing.chain: Thru BYPASS is kept per scene and track and reported once per change", "[routing]")
{
    ChainRig c;
    CHECK(c.stage->thruBypassChanged());
    CHECK_FALSE(c.stage->thruBypassChanged());
    c.stage->set(RoutingParam::ThruBypass, routingtest::trackScope(1, 2), 1.0f); // scene 2, track 3: not current
    CHECK(c.stage->thruBypassMask() == 0);
    CHECK_FALSE(c.stage->thruBypassChanged());
    c.stage->set(RoutingParam::ThruBypass, routingtest::trackScope(0, 5), 1.0f);
    CHECK(c.stage->thruBypassMask() == 1u << 5);
    CHECK(c.stage->thruBypassChanged());
    c.stage->setScene(1);
    CHECK(c.stage->thruBypassMask() == 1u << 2);
    CHECK(c.stage->thruBypassChanged());
}

TEST_CASE("routing.chain: legacy direct outputs cannot take a deck away from the mixer",
          "[routing][direct]")
{
    ChainRig c;
    const auto directChannel = [&](int n) { return c.b->port[static_cast<std::size_t>(engine::kDirectFirst + n)]; };
    const auto direct = [&](int track, int index)
    { c.stage->set(RoutingParam::DirectAssign, routingtest::trackScope(0, track), static_cast<float>(index)); };
    assign(c, 0, 2); // track 1 → OUT 3-4
    direct(0, 2);    // ... and direct 3-4
    direct(1, 7);    // track 2 → direct 3 (mono)
    for (int b = 0; b < 5; ++b)
        c.dc(0b111);
    // Connect a partial device, then all USB outputs. The saved mono and
    // stereo assignments must leave every deck in the internal master.
    for (auto ports : std::array<std::uint8_t, 3> {0, 4, 255})
    {
        c.stage->setTopology({.outputs = 0x1F, .direct = ports});
        for (int b = 0; b < 5; ++b)
            c.dc(0b111);
        CHECK(c.stage->directTracks() == 0u);
        CHECK(directChannel(2) == nullptr);
        CHECK(directChannel(3) == nullptr);
        CHECK(c.peak(OutPort::Main) == 1.5f);
        CHECK(c.peak(OutPort::Out34) == 0.0f);
    }
    c.stage->set(RoutingParam::AssignMode, sceneScope(0), 1.0f);
    for (auto ports : std::array<std::uint8_t, 2> {255, 0})
    {
        c.stage->setTopology({.outputs = 0x1F, .direct = ports});
        for (int b = 0; b < 6; ++b)
            c.dc(0b111);
        CHECK(directChannel(2) == nullptr);
        CHECK(c.stage->directTracks() == 0u);
        CHECK(c.peak(OutPort::Main) == 0.5f);
        CHECK(c.peak(OutPort::Out34) == 0.5f);
        CHECK(c.peak(OutPort::Out56) == 0.5f);
    }
}

TEST_CASE("routing.chain: pad cues fade independently and restore the scene bus", "[cue][routing]")
{
    ChainRig c;
    c.stage->set(RoutingParam::AssignMode, sceneScope(0), 1.0f); // cue deck two on OUT 3-4
    c.stage->set(RoutingParam::HeadphoneCue, sceneScope(0), 2.0f);
    c.stage->setHeadphoneVolume(127);
    engine::mix::StripParams strip;
    strip.mute = true;
    c.mixer->setStrip(0, 0, strip, 0);
    strip.mute = false;
    strip.volume = 0;
    c.mixer->setStrip(0, 3, strip, 0);
    c.mixer->prepare(44100.0, kN);
    // Let the initial external mode and HP CUE fades settle before checking the pad selection.
    const auto source = [](int t, int) { return t == 0 ? 0.25f : t == 3 ? 0.125f : 0.0625f; };
    for (int i = 0; i < 6; ++i)
        c.block(0xFu, source);
    const auto run = [&](std::uint16_t pads, int blocks, std::uint32_t active = 0xFu) {
        for (int i = 0; i < blocks; ++i)
        {
            c.b->cueCapture = c.stage->headphones().beginCue({pads});
            c.block(active, source);
            CHECK(c.peak(OutPort::Main) == 0.0f); // muted deck one
            CHECK(c.peak(OutPort::Out34) == 0.0625f);
            REQUIRE(c.stage->resampleTap(0) != nullptr);
            CHECK(c.stage->resampleTap(0)[0] == 0.125f);
        }
        REQUIRE(c.port(OutPort::Phones, 0) != nullptr);
        return c.port(OutPort::Phones, 0)[0];
    };
    CHECK(run(0, 1) == 0.0625f);
    CHECK(run(1, 1) == 0.0625f);
    CHECK(run(1, 1) == 0.15625f);
    CHECK(run(1, 1) == 0.25f);
    CHECK(run(0x9, 3) == 0.375f);
    CHECK(run(0x8, 3) == 0.125f);
    CHECK(run(0x8, 1, 0x7u) == 0.0f); // idle tap never repeats the last playing block
    CHECK(run(0, 3) == 0.0625f);
    CHECK(c.b->cueCapture == 0);
    CHECK(c.stage->headphones().requested() == engine::mix::Cue::Out34);
}

TEST_CASE("routing.chain: deck cue fades the sampler monitor out and follows the headphone level", "[cue][routing]")
{
    ChainRig c;
    c.stage->setHeadphoneVolume(127);
    c.b->phonesAuxActive = true;
    for (int i = 0; i < kN; ++i)
    {
        c.b->phonesAux.l[i] = 0.125f;
        c.b->phonesAux.r[i] = 0.0625f;
    }
    c.stage->set(RoutingParam::Monitor, base::Scope::project(), 1.0f);
    c.stage->set(RoutingParam::MonitorLevel, base::Scope::project(), 100.0f);
    c.b->inputL = c.b->phonesAux.l;
    c.b->inputR = c.b->phonesAux.r;
    const auto block = [&](std::uint16_t mask) {
        c.b->cueCapture = c.stage->headphones().beginCue({mask});
        c.dc(1, 0.25f);
    };
    for (int i = 0; i < 6; ++i)
        block(0);
    // The cue and master carry the same deck and auxiliary signal. Only the
    // input monitor fades, starting from its current level on a mid-fade switch.
    float monitor = 1.0f;
    float delta = 0.0f;
    int previous = 0;
    for (auto mask : {1, 1, 0, 1, 1, 1})
    {
        block(static_cast<std::uint16_t>(mask));
        if (mask != previous)
            delta = ((mask ? 0.0f : 1.0f) - monitor) / 128.0f;
        previous = mask;
        for (int i = 0; i < kN; ++i)
        {
            CHECK(c.port(OutPort::Phones, 0)[i] == 0.375f + 0.125f * monitor);
            CHECK(c.port(OutPort::Phones, 1)[i] == 0.3125f + 0.0625f * monitor);
            if (monitor != (mask ? 0.0f : 1.0f))
                monitor += delta;
        }
    }
    c.stage->setHeadphoneVolume(0);
    for (int i = 0; i < 3; ++i)
        block(1);
    CHECK(c.peak(OutPort::Phones) == 0.0f);
    CHECK(c.peak(OutPort::Main) == 0.375f);
    c.stage->setHeadphoneVolume(127);
    c.stage->router().setMuteAll(true);
    for (int i = 0; i < 3; ++i)
        block(1);
    CHECK(c.peak(OutPort::Phones) == 0.0f);
    CHECK(c.peak(OutPort::Main) == 0.0f);
    c.stage->router().setMuteAll(false);
    for (int i = 0; i < 3; ++i)
        block(1);
    CHECK(c.peak(OutPort::Phones) == 0.375f);
}

TEST_CASE("routing.chain: line cue is independent of sampler source, monitor and main", "[cue][routing]")
{
    using Input = base::CueInput;
    ChainRig c;
    engine::StereoBlock line {}, sampler {};
    for (int i = 0; i < kN; ++i)
    {
        line.l[i] = 0.25f;
        line.r[i] = -0.125f;
        sampler.l[i] = sampler.r[i] = 0.0625f;
    }
    c.b->inputs[model::input::kInLineL] = line.l;
    c.b->inputs[model::input::kInLineR] = line.r;
    c.b->inputL = sampler.l;
    c.b->inputR = sampler.r;
    c.stage->setHeadphoneVolume(127);
    c.stage->set(RoutingParam::Monitor, base::Scope::project(), 1.0f);
    const auto render = [&](base::CueSelection cue, int blocks) {
        for (int i = 0; i < blocks; ++i)
        {
            c.b->cueCapture = c.stage->headphones().beginCue(cue);
            c.dc(3, 0.125f);
        }
        REQUIRE(c.port(OutPort::Phones, 0) != nullptr);
        REQUIRE(c.port(OutPort::Phones, 1) != nullptr);
        CHECK(c.peak(OutPort::Main) == 0.3125f);
        REQUIRE(c.stage->resampleTap(0) != nullptr);
        CHECK(c.stage->resampleTap(0)[0] == 0.3125f);
    };
    const auto check = [&](float left, float right) {
        CHECK(c.port(OutPort::Phones, 0)[0] == left);
        CHECK(c.port(OutPort::Phones, 1)[0] == right);
    };
    render({}, 6);
    check(0.3125f, 0.3125f);
    render({0, Input::In1}, 3);
    check(0.25f, 0.25f);
    render({0, Input::In2}, 1);
    check(0.25f, 0.25f);
    render({0, Input::In2}, 1);
    check(0.0625f, 0.0625f);
    render({0, Input::In2}, 1);
    check(-0.125f, -0.125f);
    render({1, Input::Stereo}, 3);
    check(0.375f, 0.0f);
    render({1, Input::Off}, 3);
    check(0.125f, 0.125f); // Deck cue alone, with no line selected
    c.b->inputs[model::input::kInLineL] = nullptr;
    render({1, Input::In1}, 3);
    check(0.125f, 0.125f);
    render({}, 3);
    check(0.3125f, 0.3125f);
}

TEST_CASE("routing.chain: switching live inputs mid-fade never doubles or dips the same monitored signal", "[cue][routing]")
{
    using Input = base::CueInput;
    ChainRig c;
    engine::StereoBlock in {};
    for (int i = 0; i < kN; ++i)
        in.l[i] = in.r[i] = 0.25f;
    c.b->inputL = c.b->inputs[model::input::kInLineL] = in.l;
    c.b->inputR = c.b->inputs[model::input::kInLineR] = in.r;
    c.stage->setHeadphoneVolume(127);
    c.stage->set(RoutingParam::Monitor, base::Scope::project(), 1.0f);
    for (int i = 0; i < 6; ++i)
        c.dc(0);
    for (auto input : {Input::In1, Input::In2, Input::Stereo, Input::Off, Input::In2, Input::Off, Input::Off})
    {
        c.b->cueCapture = c.stage->headphones().beginCue({0, input});
        c.dc(0);
        for (int side = 0; side < 2; ++side)
        {
            const auto* phones = c.port(OutPort::Phones, side);
            REQUIRE(phones != nullptr);
            for (int i = 0; i < kN; ++i)
                CHECK(phones[i] == 0.25f);
        }
    }
}

TEST_CASE("routing.chain: a dry cue respects chokes and rejects invalid input samples", "[cue][routing]")
{
    ChainRig c;
    Doubler insert;
    c.hooks.insert[0] = &insert;
    c.stage->setHeadphoneVolume(127);
    engine::StereoBlock in {};
    in.l[0] = std::numeric_limits<float>::quiet_NaN();
    c.b->inputs[model::input::kInLineL] = in.l;
    const auto run = [&] {
        c.b->cueCapture = c.stage->headphones().beginCue({1, base::CueInput::In1});
        c.dc(1, 0.125f);
    };
    for (int i = 0; i < 6; ++i)
        run();
    REQUIRE(c.port(OutPort::Phones, 0) != nullptr);
    CHECK(c.port(OutPort::Phones, 0)[0] == 0.125f);
    CHECK(c.peak(OutPort::Main) == 0.25f);
    c.mixer->hardMute(0);
    run();
    CHECK(c.peak(OutPort::Phones) == 0.0f);
}
