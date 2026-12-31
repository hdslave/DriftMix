// Cloud Pop glass aligns with the touch keys on whole panel pixels.
#pragma once

#include "gui/core/Layout.h"

#include <algorithm>
#include <array>
#include <string_view>

namespace gui::theme::cloud
{
inline constexpr float px = touch::kToCanvas;
inline constexpr int margin = 10;
// The first row of controls begins ten pixels below the toolbar. Split that
// space evenly on either side of the top edge of the frosted sheet.
inline constexpr RectF sheet {0, layout::bodyY + layout::gap, layout::canvasW, layout::bodyH - layout::gap};
// Project, tempo, scene, position, two source keys and the menu or track controls.
using Toolbar = std::array<RectF, 6 + layout::menuCount>;
inline constexpr RectF stripLabel {300 * px, 419 * px, 200 * px, 40 * px};
inline constexpr RectF compactStrip {margin * px, 412 * px, layout::canvasW - 2 * margin * px, 64 * px};
inline constexpr RectF stripFace {margin * px, 401 * px, layout::canvasW - 2 * margin * px, 75 * px};
constexpr float keyRadius(RectF key) noexcept { return key.h * (key.w <= 126 ? 0.43f : 0.36f); }
// Centre the bar beads under the 60 px beat graphic and the position digits.
// Leave extra room at the curved ends of the glass, even with SHIFT held.
inline constexpr int barWidth = 65;
inline constexpr RectF barStrip(RectF position) noexcept
{
    const float w = std::min(barWidth * px, position.w - 18 * px);
    return {position.x + (position.w - w) / 2, position.y, w, position.h - px};
}

inline constexpr int beatWidth = 60, beatHeight = 20;
const std::uint32_t* beatFrame(std::string_view position) noexcept;
void drawToolbar(DrawList& dl, const Toolbar& keys, std::uint32_t ink);
void drawStrip(DrawList& dl, std::uint32_t ink, bool labelOnly, bool compact);

// A single lens encloses a sequencer step and its number.
inline constexpr float bankRadius = 11 * px;
void drawSteps(DrawList& dl, RectF first, float pitch, std::uint32_t ink);

// Track Menu and Utility share one sheet of refracted sky. Only the geometry
// belongs here. Focus, names, plots and settings are drawn live above it.
class Panels
{
public:
    void add(RectF rect, float radius);
    void draw(DrawList& dl, std::uint32_t ink) const;
    // For a dynamic layout, queue the image behind the controls, collect the
    // hit rectangles as they are drawn, then update it before the frame ends.
    static void queue(DrawList& dl, std::uint32_t ink);
    void update() const;

private:
    struct Face
    {
        RectF rect;
        float radius;
    };
    std::array<Face, 32> faces_ {}; // also covers the touch strip picker and its navigation keys
    std::size_t count_ = 0;
};

inline constexpr RectF utilityTitle {16, 152, 1248, 64};
inline constexpr RectF listFace(RectF r) noexcept { return {r.x, r.y + 2, r.w, r.h - 4}; }
} // namespace gui::theme::cloud
