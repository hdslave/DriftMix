// Shared by the player keys in the top bar and the deck strips.
#pragma once

#include "gui/core/PerformanceLayout.h"
#include "gui/theme/Draw.h"

#include <cmath>

namespace gui
{
struct DeckIndicator
{
    bool playing = false, waiting = false, cueing = false;

    void draw(DrawList& dl, const tokens::Palette& p, float x, float cy, bool muted = false) const
    {
        if (! playing && ! waiting)
        {
            for (float offset : {-9.0f, 3.0f})
                dl.fill({x + offset, cy - 11, 6, 22}, muted ? p.text3 : p.text2, 1);
            return;
        }

        // Snap the 12 columns to the panel. Fractional heights smooth the slopes
        // without blending neighbouring columns into one another.
        constexpr float px = layout::performance::px;
        const auto ink = muted ? p.text2 : (waiting || cueing ? p.warn : draw::playKey(p));
        const float left = std::round(x / px) - 6;
        const float middle = std::floor(cy / px) + 0.5f;
        const DrawList::Together triangle(dl);
        for (int i = 0; i < 12; ++i)
        {
            const auto col = static_cast<float>(i);
            const float height = 12.5f - col;
            dl.fill({(left + col) * px, (middle - height / 2) * px, px, height * px}, ink);
        }
    }
};
} // namespace gui
