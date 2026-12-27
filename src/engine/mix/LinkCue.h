// One network producer, one headphone consumer. A flush marks the end of an audition without
// touching the reader's cursor or reusing samples that might still be in a running callback.
#pragma once

#include "base/Limits.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace engine::mix
{
class LinkCue
{
public:
    struct Frame
    {
        float left, right;
    };
    static constexpr unsigned kFrames = 336; // 7 ms at 48 kHz
    using Packet = std::array<Frame, kFrames>;

    // Network thread only.
    bool push(const Packet& packet) noexcept;
    void flush() noexcept { boundary_.store(write_.load(std::memory_order_relaxed), std::memory_order_release); }

    // Audio thread. Only adds to the PFL pair, before split, blend and headphone volume.
    void prepare(double rate) noexcept;
    void mix(float* left, float* right, bool selected) noexcept;

private:
    static constexpr unsigned kCapacity = 2048;
    static constexpr unsigned kMask = kCapacity - 1;
    std::array<Frame, kCapacity> pcm_{};
    std::atomic<unsigned> read_{0}, write_{0}, boundary_{0};
    unsigned seen_ = 0;
    float ratio_ = 48000.0f / static_cast<float>(base::kEngineRate), phase_ = 0.0f;
    bool playing_ = false;
    Frame last_{};
    float gain_ = 0.0f;
};
} // namespace engine::mix
