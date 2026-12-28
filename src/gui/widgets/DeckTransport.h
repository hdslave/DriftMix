// One transport target across the overview, channel strips and full player. Show what a press does:
// a held preview is not latched, so PLAY keeps the preview rolling after CUE is released.
#pragma once

#include "gui/core/Widget.h"
#include "gui/theme/Draw.h"

#include <algorithm>

namespace gui
{
inline void deckTransport(DrawList& dl, const UiContext& ctx, RectF r, bool ready, bool playing, bool focused = false,
                          std::string_view label = {})
{
    const auto& p = ctx.palette;
    const bool running = ready && playing;
    const auto face = ! ready ? p.surface1 : running ? p.play : p.surface2;
    const auto ink = ! ready ? p.text3 : running ? p.bg : p.play;
    draw::controlFace(dl, p, r, face, tokens::radiusS, focused);
    const float cx = r.x + r.w / 2, cy = r.y + r.h / 2 - (label.empty() ? 0.0f : 12.0f);
    const float size = std::min({52.0f, r.h * (label.empty() ? 0.65f : 0.39f), r.w * 0.55f});
    if (! label.empty())
        dl.text(cx, CapMid{r.bottom() - 17}, Align::Centre, TextStyleId::Label,
                running || ! ready ? ink : p.text1, label);
    if (running)
    {
        for (float side : {-1.0f, 1.0f})
            dl.fill({cx + size * (side * 0.24f - 0.13f), cy - size / 2, size * 0.26f, size}, ink, 2);
    }
    else
    {
        // Filled triangle at the panel's native scale, independent of the text atlas.
        constexpr int columns = 16;
        const float w = 0.85f * size / columns;
        for (int i = 0; i < columns; ++i)
        {
            const float h = size * (1 - static_cast<float>(i) / columns);
            dl.fill({cx - size * 0.32f + w * static_cast<float>(i), cy - h / 2, w + 1.6f, h}, ink);
        }
    }
    if (focused)
        draw::focusRing(dl, p, r, tokens::radiusS);
}
} // namespace gui
