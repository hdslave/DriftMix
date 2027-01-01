#include "bench/harness/Bench.h"

#include "platform/imx6/io/CodecMap.h"
#include "platform/imx6/io/DdjAudio.h"
#include "platform/imx6/io/DdjRefill.h"

#include <array>

BENCH(sp16_output_words, 25000)
{
    using namespace platform::imx6;
    constexpr int frames = 64;
    std::array<std::array<float, frames>, 8> signals{};
    std::array<const float*, 8> channels{};
    for (std::size_t ch = 0; ch < channels.size(); ++ch)
    {
        for (int frame = 0; frame < frames; ++frame)
            signals[ch][static_cast<std::size_t>(frame)] =
                0.03125f * static_cast<float>(frame - 32) + 0.031f * static_cast<float>(ch);
        channels[ch] = signals[ch].data();
    }
    std::array<std::int16_t, frames * boards::kMainPcmChannels> tdm{};
    std::array<std::int32_t, frames * 2> phones{};
    io::PhonesOutput phonesOutput;
    state.run(
        [&]
        {
            io::packTdm(channels, frames, boards::kTdmMap, -0.5f, tdm.data());
            phonesOutput.pack(channels[0], channels[1], frames, -0.5f, phones.data());
            bench::doNotOptimize(tdm.data());
            bench::doNotOptimize(phones.data());
        });
}

// Pair a normal transfer with its longer neighbour. Allow packing 2% of the 4 ms.
BENCH(ddj_output_pair, 80000)
{
    std::array<std::array<float, 89>, 4> signals {};
    std::array<float*, 4> channels {};
    for (std::size_t c = 0; c < channels.size(); ++c)
    {
        for (std::size_t i = 0; i < signals[c].size(); ++i)
            signals[c][i] = 0.025f * (static_cast<float>(i) - 44.0f) + 0.031f * static_cast<float>(c);
        channels[c] = signals[c].data();
    }
    std::array<std::uint8_t, 88 * 18> first {};
    std::array<std::uint8_t, 89 * 18> second {};
    state.disableBatching();
    state.run([&] {
        platform::imx6::io::packDdjOutput({{}, channels, 88}, first.data());
        platform::imx6::io::packDdjOutput({{}, channels, 89}, second.data());
        bench::doNotOptimize(first.data());
        bench::doNotOptimize(second.data());
    });
}

// One held transfer with stale wakeups before, on and after both deadlines.
// Only the scheduling decisions are timed. Leave the USB waits to the worker.
BENCH(ddj_refill_checks, 2000)
{
    platform::imx6::io::DdjRefill refill;
    std::array<std::int64_t, 6> offsets {750'000, 1'000'000, 1'000'000, 1'250'000, 1'500'000, 1'750'000};
    std::int64_t wake = 8'000'000'000;
    state.run([&] {
        bench::doNotOptimize(offsets.data());
        refill.start(wake);
        for (const auto offset : offsets)
            if (refill.nextNs())
            {
                bench::doNotOptimize(refill.resume(wake + offset));
                const auto since = offset == offsets.front() ? 0 : wake + offsets.front();
                bench::doNotOptimize(refill.retryDelayNs(wake + offset, since));
            }
        bench::doNotOptimize(refill.nextNs());
        wake += 2'000'000;
    });
}
