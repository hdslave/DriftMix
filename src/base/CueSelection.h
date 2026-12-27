// Temporary headphone sources, independent of the project's scene output assignment.
// One atomic snapshot lets CLEAR CUE change both the track mask and the input on the same block.
#pragma once

#include <cstdint>

namespace base
{
enum class CueInput : std::uint8_t { Off, In1, In2, Stereo, Link, LinkSend };

enum class LinkState : std::uint8_t { Off, Waiting, Ready, Preview, MixerPresent, Unavailable, Negotiating, MixerOff, NoSlot };

struct CueSelection
{
    std::uint16_t pads = 0; // bit 0 is pad 1
    CueInput input = CueInput::Off;
    std::uint8_t blend = 0; // 0..100 percent master, 101 = split mono (cue L, master R)
    static constexpr std::uint8_t kSplit = 101;

    constexpr bool active() const noexcept { return pads != 0 || input != CueInput::Off; }
    constexpr bool operator==(const CueSelection&) const = default;
};
} // namespace base
