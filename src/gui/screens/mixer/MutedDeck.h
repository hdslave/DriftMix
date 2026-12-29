// Shared by the deck strips and the two waveform layouts.
#pragma once

#include "gui/theme/Theme.h"
#include "gui/widgets/SongCard.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace gui::screens
{
inline std::uint32_t greyInk(std::uint32_t rgb) noexcept
{
    const auto y = (54 * (rgb >> 16 & 255u) + 183 * (rgb >> 8 & 255u) + 19 * (rgb & 255u)) >> 8;
    return (rgb & 0xff000000u) | (y * 0x010101u);
}

inline tokens::Palette mutedDeckPalette(const tokens::Palette& source) noexcept
{
    auto p = source;
    p.text1 = greyInk(source.text2);
    p.text2 = p.text3 = greyInk(source.text3);
    p.accent = p.play = p.warn = p.text1;
    return p;
}

// One small reusable thumbnail per visible deck. Cover serials are unique, even after a song is unloaded.
class MutedCover
{
public:
    const Image& get(const SongCard& card) noexcept
    {
        const auto& original = card.cover;
        if (! original.pixels || card.info.pixels.size() != pixels_.size())
            return original;
        if (image_.serial != original.serial)
        {
            std::transform(card.info.pixels.begin(), card.info.pixels.end(), pixels_.begin(), greyInk);
            image_ = original;
            image_.pixels = pixels_.data();
        }
        return image_;
    }

private:
    std::array<std::uint32_t, base::SongInfo::kSize * base::SongInfo::kSize> pixels_;
    Image image_;
};
} // namespace gui::screens
