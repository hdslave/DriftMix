// DriftMix follows the physical pad order. Stored per-pattern choices override these defaults.
#pragma once

#include "base/Limits.h"

#include <array>
#include <cstdint>

namespace base
{
inline constexpr std::uint16_t kDeckGroupB = 0b1100; // A: pads 1–2. B: pads 3–4.
inline constexpr auto kDeckSides = [] {
    std::array<bool, kTracks> sides {};
    for (int t = 0; t < kDecks; ++t)
        sides[static_cast<std::size_t>(t)] = (kDeckGroupB & (1u << t)) != 0;
    return sides;
}();
} // namespace base
