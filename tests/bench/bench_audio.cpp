#include "bench/harness/Bench.h"

#include "audio/bridge/SecondaryBridge.h"
#include "hal/DdjAudio.h"

#include <array>

// Two adjacent 2 ms transfers including their 64-frame master writes.
// Allow 10% of those 4 ms for the bridge alone. No USB or deck synthesis.
namespace
{
void ddjPair(bench::State& state, bool cue, dsp::AsrcQuality quality = dsp::AsrcQuality::Standard)
{
    using namespace audio::bridge;
    BridgeConfig config;
    config.quality = quality;
    config.masterPeriod = 64;
    config.devicePeriod = 96;
    config.deviceOutputs = 4;
    config.fixedPlaybackHz = hal::kDdj1000PeriodsPerSecond;
    SecondaryBridge bridge;
    bridge.prepare(config);
    BridgeRoute route;
    std::array<std::array<float, 64>, 4> mix {};
    std::array<const float*, 4> inputs {};
    std::array<std::array<float, 96>, 4> usb {};
    std::array<float*, 4> outputs {};
    for (int i = 0; i < 4; ++i)
    {
        route.setOutput(i, i);
        const auto c = static_cast<std::size_t>(i);
        if (i < 2 || cue)
            mix[c].fill(0.125f * static_cast<float>(i + 1));
        inputs[c] = mix[c].data();
        outputs[c] = usb[c].data();
    }
    bridge.setRoute(route);

    std::int64_t frame = 0;
    std::uint64_t period = 0;
    const auto transfer = [&] {
        const auto wake = static_cast<std::int64_t>(period + 1) * 2'000'000;
        while ((frame + 64) * 1'000'000'000 / 44100 <= wake)
        {
            bridge.beginPeriod(64, static_cast<std::uint64_t>(frame / 64), frame * 1'000'000'000 / 44100);
            bridge.endPeriod(inputs.data(), 4, 64);
            frame += 64;
        }
        const int n = period % 5 == 4 ? 89 : 88;
        bench::doNotOptimize(bridge.deferPlayback(n));
        bridge.process({{}, outputs, n, period++, wake});
        bench::doNotOptimize(outputs.data());
    };
    for (int i = 0; i < 750; ++i)
        transfer();
    state.disableBatching();
    state.run([&] {
        transfer();
        transfer();
    });
}
} // namespace

BENCH(ddj_bridge_pair, 400000)
{
    ddjPair(state, true);
}

BENCH(ddj_bridge_idle_cue, 400000)
{
    ddjPair(state, false);
}

BENCH(ddj_bridge_high_pair, 400000)
{
    ddjPair(state, true, dsp::AsrcQuality::High);
}
