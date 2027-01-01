// Timing for a held DDJ transfer. Only the USB worker owns this state.
#pragma once

#include "hal/DdjAudio.h"

#include <cstdint>

namespace platform::imx6::io
{
class DdjRefill
{
public:
    // Anchor both checks to the IN that supplied the packet sizes. An
    // intervening OUT completion must not restart the wait from zero.
    void start(std::int64_t wake) noexcept
    {
        wakeNs_ = wake;
        nextNs_ = wake + kPeriodNs / 2;
    }

    std::int64_t wakeNs() const noexcept { return wakeNs_; }
    std::int64_t nextNs() const noexcept { return nextNs_; }

    // Keep a final chance for a slow render, leaving two USB packets
    // before the next IN. A late wake covers both checks in one pass.
    void expired(std::int64_t now) noexcept
    {
        const auto last = wakeNs_ + 3 * kPeriodNs / 4;
        nextNs_ = nextNs_ && nextNs_ < last && now < last ? last : 0;
    }

private:
    static constexpr std::int64_t kPeriodNs = 1'000'000'000 / hal::kDdj1000PeriodsPerSecond;
    std::int64_t wakeNs_ = 0;
    std::int64_t nextNs_ = 0;
};
} // namespace platform::imx6::io
