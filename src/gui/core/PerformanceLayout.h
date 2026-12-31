// The deck grid is shared by the performance header, HOME strips and action keys.
#pragma once

#include "gui/core/Touch.h"
#include "gui/render/DrawList.h"

#include <array>
#include <cstddef>

namespace gui::layout::performance
{
// Native 800-pixel coordinates. The spare pixel belongs to the middle gutter.
inline constexpr std::array<int, 4> left{10, 206, 403, 599};
inline constexpr int width = 191;
inline constexpr int narrow = 53;
inline constexpr int split = width - narrow;
inline constexpr float px = touch::kToCanvas;

// Both rows share the same horizontal gaps. The DECK tab lines up with SOURCE.
inline constexpr int keyGap = 3;
inline constexpr int sideWidth = 76;
inline constexpr float consoleTabWidth = (left.front() + sideWidth) * px;
inline constexpr float consoleActionBottom = 407 * px;
inline constexpr float consoleTabY = consoleActionBottom + 2 * px;
inline constexpr float waveActionWidth = 174;
inline constexpr float waveTabWidth = 16 + waveActionWidth;
inline constexpr float actionBottom = 412 * px;

// Convert each absolute edge once so adjacent touch targets agree even on the last deck.
constexpr RectF bounds(int from, int to, float top, float bottom) noexcept
{
    const float start = static_cast<float>(from) * px;
    const float end = static_cast<float>(to) * px;
    return {start, top, end - start, bottom - top};
}

constexpr RectF rect(int column, int from, int to, float top, float bottom) noexcept
{
    const int x = left[static_cast<std::size_t>(column)];
    return bounds(x + from, x + to, top, bottom);
}

constexpr RectF inset(RectF r) noexcept
{
    return {r.x + px, r.y + px, r.w - 2 * px, r.h - 2 * px};
}
} // namespace gui::layout::performance
