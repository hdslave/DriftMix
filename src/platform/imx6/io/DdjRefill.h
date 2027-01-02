// Timing for a held DDJ transfer. Only the USB worker owns this state.
#pragma once

#include "hal/DdjAudio.h"

#include <algorithm>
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
        writerWaited_ = false;
        retryOffsetNs_ = 0;
        backoff_ = Backoff::Normal;
        wakeNs_ = wake;
        nextNs_ = wake + kPeriodNs / 2;
    }

    std::int64_t wakeNs() const noexcept { return wakeNs_; }
    std::int64_t nextNs() const noexcept { return nextNs_; }
    std::int64_t lastNs() const noexcept { return wakeNs_ + 3 * kPeriodNs / 4; }

    // Leave the first three microframes to USB. Keep this point fixed
    // across OUT completions, just like the two fallback checks.
    std::int64_t writerNs() const noexcept { return wakeNs_ + 3 * kMicroframeNs; }

    // A quiet descriptor and a stale wake share one writer wait per IN.
    // No later completion or signal can restart the wait for that period.
    bool canWaitForWriter(std::int64_t now) const noexcept { return ! writerWaited_ && now < lastNs(); }
    void markWriterWait() noexcept { writerWaited_ = true; }

    // Keep a final chance for a slow render, leaving two USB packets
    // before the next IN. A late wake covers both checks in one pass.
    bool takeDue(std::int64_t now) noexcept
    {
        if (! nextNs_ || now < nextNs_)
            return false;
        const auto last = lastNs();
        nextNs_ = now < last ? last : 0;
        return true;
    }

    // Observe each timed backoff once. If a check is already due, leave
    // the zero-time poll in charge so a pending completion goes first.
    bool resume(std::int64_t now) noexcept
    {
        if (backoff_ != Backoff::Waiting)
            return false;
        const auto late = now - (wakeNs_ + retryOffsetNs_);
        if (late >= 2 * kMicroframeNs)
            backoff_ = Backoff::LatePacket;
        else
            backoff_ = late >= kMicroframeNs ? Backoff::LateMicroframe : Backoff::Normal;
        return backoff_ != Backoff::Normal && now < nextNs_;
    }

    // A zero stalledSince marks the first stale wake. Allow one immediate
    // retry per microframe. If the last wait overshot by a full packet,
    // shorten the interval from one microframe before the first check.
    std::int64_t retryDelayNs(std::int64_t now, std::int64_t stalledSince) noexcept
    {
        const bool due = takeDue(now);
        if (! nextNs_)
            return 0;
        const auto retryAt = wakeNs_ + retryOffsetNs_;
        if (due || ! stalledSince || now >= retryAt)
        {
            const auto elapsed = now - wakeNs_;
            const bool urgent = backoff_ == Backoff::LatePacket && elapsed >= kPeriodNs / 2 - kMicroframeNs;
            retryOffsetNs_ = static_cast<std::int32_t>(elapsed + (urgent ? kShortRetryNs : kMicroframeNs));
            return 0;
        }
        // After a late sleep and sustained stale wakes, let USB interrupt
        // the final quarter-microframe before a check. Capping retryAt
        // gives this chance only once, even on a continuously ready fd.
        if (backoff_ != Backoff::Normal && now - stalledSince >= kMicroframeNs &&
            retryAt > nextNs_ && nextNs_ - now <= kShortRetryNs)
        {
            retryOffsetNs_ = static_cast<std::int32_t>(nextNs_ - wakeNs_);
            return 0;
        }
        const auto until = std::min(retryAt, nextNs_);
        retryOffsetNs_ = static_cast<std::int32_t>(until - wakeNs_);
        backoff_ = Backoff::Waiting;
        return until - now;
    }

private:
    static constexpr std::int64_t kPeriodNs = 1'000'000'000 / hal::kDdj1000PeriodsPerSecond;
    static constexpr std::int64_t kMicroframeNs = 125'000;
    static constexpr std::int64_t kShortRetryNs = kMicroframeNs / 4;
    enum class Backoff : std::uint8_t { Normal, Waiting, LateMicroframe, LatePacket };
    std::int64_t wakeNs_ = 0;
    std::int64_t nextNs_ = 0;
    // Offset within a single 2 ms transfer, never an absolute timestamp.
    std::int32_t retryOffsetNs_ = 0;
    Backoff backoff_ = Backoff::Normal;
    bool writerWaited_ = false;
};
} // namespace platform::imx6::io
