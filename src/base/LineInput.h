// A single stereo source has one destination. Session routing always starts off.
#pragma once

#include "base/Limits.h"

#include <cstdint>

namespace base
{
struct LineInput
{
    static constexpr int kThru = kLineTrack + 1;
    std::uint8_t route = 0; // 0 off, 1–4 replace that player, 5 independent master strip
    std::uint8_t level = 100; // fifth strip only
    bool mute = false;
    std::uint8_t reserved = 0;
    bool valid() const noexcept { return route <= kThru && level <= 127; }
};
} // namespace base
