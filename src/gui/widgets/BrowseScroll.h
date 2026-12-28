#pragma once

#include "gui/core/Touch.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/ListTable.h"

#include <algorithm>
#include <cmath>

namespace gui
{
// Track the finger in canvas units. Only a tap that began on a stationary list may activate a row.
class BrowseScroll
{
public:
    bool moving() const { return settling_ || dragging_; }
    bool animating() const { return settling_; }
    float offset() const { return offset_; }

    void cancel()
    {
        pressed_ = -1;
        dragging_ = settling_ = false;
        offset_ = velocity_ = 0;
    }

    void frame(double now, int& first)
    {
        if (! settling_)
            return;
        const auto t = static_cast<float>(std::clamp((now - since_) / duration_, 0.0, 1.0));
        if (t >= 1)
        {
            first = target_;
            cancel();
            return;
        }
        const float left = 1 - t;
        place(start_ + (target_ * pitch - start_) * (1 - left * left * left), first);
    }

    template<class Tap>
    bool handle(const hal::ControlEvent& e, double now, bool reduceMotion, int count, int& first, Tap tap)
    {
        constexpr RectF area {ListTable::kPanel.x, ListTable::kRowY0, ListTable::kPanel.w, pitch * ListTable::kVisible};
        const float x = touch::x(e), y = touch::y(e);
        if (e.value == touch::kDown)
        {
            if (! contains(area, x, y))
                return false;
            frame(now, first);
            dragging_ = settling_ || offset_ > 0; // catching a flick cannot also pick a song
            settling_ = false;
            velocity_ = 0;
            max_ = std::max(0, count - ListTable::kVisible);
            start_ = first * pitch + offset_;
            pressed_ = static_cast<int>((start_ + y - area.y) / pitch);
            x_ = x;
            y_ = lastY_ = y;
            lastMs_ = now;
            return true;
        }
        if (pressed_ < 0)
            return false;
        constexpr float slop = 13; // about eight physical pixels
        const float dy = y - y_;
        dragging_ |= std::abs(dy) > slop || std::abs(x - x_) > slop;
        if (dragging_)
        {
            const double elapsed = now - lastMs_;
            if (y != lastY_ && elapsed > 0)
            {
                const auto speed = (lastY_ - y) / static_cast<float>(std::max(elapsed, 8.0));
                velocity_ = std::clamp(0.35f * velocity_ + 0.65f * speed, -3.0f, 3.0f);
                lastY_ = y;
                lastMs_ = now;
            }
            place(start_ - dy, first);
        }
        if (e.value != touch::kUp)
            return true;
        const int row = pressed_;
        pressed_ = -1;
        if (! dragging_)
        {
            if (row < count && contains(area, x, y) && row == first + static_cast<int>((y - area.y) / pitch))
                tap(row);
            return true;
        }
        dragging_ = false;
        if (now - lastMs_ > 75 || reduceMotion || std::abs(velocity_) < 0.35f)
            velocity_ = 0;
        start_ = first * pitch + offset_;
        target_ = std::clamp(static_cast<int>(std::lround((start_ + velocity_ * 100) / pitch)), 0, max_);
        since_ = now;
        duration_ = 100.0 + 65.0 * std::abs(static_cast<double>(velocity_));
        settling_ = ! reduceMotion && std::abs(target_ * pitch - start_) > 0.5f;
        if (! settling_)
        {
            first = target_;
            cancel();
        }
        return true;
    }

private:
    void place(float position, int& first)
    {
        position = std::clamp(position, 0.0f, max_ * pitch);
        first = static_cast<int>(position / pitch);
        offset_ = position - first * pitch;
    }
    static constexpr float pitch = ListTable::kRowH;
    int pressed_ = -1, max_ = 0, target_ = 0;
    bool dragging_ = false, settling_ = false;
    float start_ = 0, x_ = 0, y_ = 0, lastY_ = 0, velocity_ = 0, offset_ = 0;
    double since_ = 0, duration_ = 0, lastMs_ = 0;
};
} // namespace gui
