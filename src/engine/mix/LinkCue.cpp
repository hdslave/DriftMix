#include "engine/mix/LinkCue.h"

#include <algorithm>

namespace engine::mix
{
bool LinkCue::push(const Packet& packet) noexcept
{
    const auto first = write_.load(std::memory_order_relaxed);
    if (first - read_.load(std::memory_order_acquire) > kCapacity - kFrames)
        return false;
    unsigned end = first;
    for (const auto& s : packet)
        pcm_[end++ & kMask] = s;
    write_.store(end, std::memory_order_release);
    return true;
}

void LinkCue::prepare(double rate) noexcept
{
    ratio_ = static_cast<float>(48000.0 / (rate > 0 ? rate : base::kEngineRate));
    read_.store(write_.load(std::memory_order_acquire), std::memory_order_release);
    playing_ = false;
    phase_ = gain_ = 0;
    last_ = {};
}

void LinkCue::mix(float* left, float* right, bool selected) noexcept
{
    auto cursor = read_.load(std::memory_order_relaxed);
    const auto boundary = boundary_.load(std::memory_order_acquire);
    const auto end = write_.load(std::memory_order_acquire);
    if (! playing_ && gain_ == 0 && cursor == end && boundary == seen_)
        return;
    if (! selected || boundary != seen_)
    {
        if (! selected)
            cursor = end;
        else if (boundary - cursor <= end - cursor)
            cursor = boundary;
        seen_ = boundary;
        phase_ = 0;
        playing_ = false;
    }
    // Two datagrams of headroom. Discard a backlog after the audio device has been stopped.
    if (end - cursor > 4 * kFrames)
    {
        cursor = end - 2 * kFrames;
        phase_ = 0;
        playing_ = false;
    }
    if (! playing_ && gain_ == 0 && selected && end - cursor >= 2 * kFrames)
        playing_ = true;
    if (! playing_ && gain_ == 0)
    {
        read_.store(cursor, std::memory_order_release);
        return;
    }
    constexpr float ramp = 1.0f / 64.0f;
    for (int i = 0; i < base::kBlockFrames; ++i)
    {
        if (playing_ && end - cursor >= 2)
        {
            const auto& a = pcm_[cursor & kMask];
            const auto& b = pcm_[(cursor + 1) & kMask];
            const Frame next{a.left + phase_ * (b.left - a.left), a.right + phase_ * (b.right - a.right)};
            gain_ = std::min(1.0f, gain_ + ramp);
            last_ = next;
            phase_ += ratio_;
            const auto step = static_cast<unsigned>(phase_);
            cursor += std::min(step, end - cursor);
            phase_ -= static_cast<float>(step);
        }
        else
        {
            if (playing_)
                cursor = end; // never splice the final sample of an underrun into the next cue
            playing_ = false;
            phase_ = 0;
            gain_ = std::max(0.0f, gain_ - ramp);
        }
        left[i] += last_.left * gain_;
        right[i] += last_.right * gain_;
    }
    read_.store(cursor, std::memory_order_release);
}
} // namespace engine::mix
