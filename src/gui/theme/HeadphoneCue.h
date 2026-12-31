#pragma once

#include "gui/theme/Theme.h"

namespace gui::theme
{
struct CueKey
{
    std::uint32_t face, label;
};

// Cloud Pop uses mint on the key and a darker teal on the pale header.
// Keep the palette's opacity during fades and the greys of muted decks.
inline CueKey activeCueKey(const tk::Palette& p, bool muted, std::uint32_t defaultLabel) noexcept
{
    if (!p.cloudPop || muted)
        return {p.warn, defaultLabel};
    return {(p.warn & 0xff000000u) | 0x31f0bau, p.text1};
}

inline std::uint32_t cueIndicator(const tk::Palette& p) noexcept
{
    return p.cloudPop ? (p.warn & 0xff000000u) | 0x005d51u : p.warn;
}
} // namespace gui::theme
