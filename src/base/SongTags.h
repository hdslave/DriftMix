#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string_view>

namespace base
{
// Browser data only. Zero means unknown. Camelot numbers alternate minor (A) and major (B).
struct SongTags
{
    std::uint16_t tempo = 0; // hundredths of a BPM
    std::uint8_t key = 0; // 1A = 1, 1B = 2, ... 12B = 24
    bool estimatedTempo = false, estimatedKey = false, checked = false;
    friend bool operator== (const SongTags&, const SongTags&) = default;
    bool complete() const noexcept { return checked || (tempo && key); }

    static std::uint16_t bpm(double v) noexcept
    {
        return v >= 1 && v <= 500 ? static_cast<std::uint16_t>(std::lround(v * 100)) : 0;
    }
    static std::uint8_t camelot(int note, bool minor) noexcept
    {
        // C major / A minor is 8. Going up a fifth advances one place.
        const int major = (note + (minor ? 3 : 0)) % 12;
        return static_cast<std::uint8_t>(1 + 2 * ((7 + major * 7) % 12) + (minor ? 0 : 1));
    }
    std::string_view keyName() const noexcept
    {
        static constexpr std::string_view names[] = {"", "1A", "1B", "2A", "2B", "3A", "3B", "4A", "4B",
            "5A", "5B", "6A", "6B", "7A", "7B", "8A", "8B", "9A", "9B", "10A", "10B", "11A", "11B", "12A", "12B"};
        return key < std::size(names) ? names[key] : names[0];
    }
    // Same or relative key, or one step around the wheel in the same mode.
    bool compatibleWith(std::uint8_t reference) const noexcept
    {
        if (! key || key > 24 || ! reference || reference > 24)
            return false;
        const int distance = std::abs((key - 1) / 2 - (reference - 1) / 2);
        return distance == 0 || ((distance == 1 || distance == 11) && (key % 2 == reference % 2));
    }
    using Label = std::array<char, 24>;
    Label bpmLabel() const noexcept
    {
        Label label {};
        if (! tempo)
            return label;
        const auto* prefix = estimatedTempo ? "~" : "";
        const int fraction = tempo % 100;
        if (fraction == 0)
            std::snprintf(label.data(), label.size(), "%s%d BPM", prefix, tempo / 100);
        else if (fraction % 10 == 0)
            std::snprintf(label.data(), label.size(), "%s%d.%d BPM", prefix, tempo / 100, fraction / 10);
        else
            std::snprintf(label.data(), label.size(), "%s%d.%02d BPM", prefix, tempo / 100, fraction);
        return label;
    }
};
} // namespace base
