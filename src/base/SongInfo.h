#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace base
{
// Optional display metadata. BPM and key are file tags, never transport or beat-grid inputs.
struct SongInfo
{
    static constexpr int kSize = 64;
    std::string title, artist, album, bpm, key;
    std::vector<std::uint32_t> pixels; // empty or one square ARGB thumbnail
};
} // namespace base
