#pragma once

#include "gui/core/Touch.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/ListTable.h"

#include <algorithm>
#include <cmath>

namespace gui
{
// Measure finger travel in panel pixels and scroll the list in canvas units.
class BrowseScroll
{
public:
    bool moving() const { return motion_ != Motion::Still; }
    bool animating() const { return motion_ == Motion::Settling; }
    float offset() const { return offset_; }

    void cancel()
    {
        pressed_ = -1;
        motion_ = Motion::Still;
        offset_ = velocity_ = 0;
    }

    void frame(double now, int& first)
    {
        if (! animating())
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
            // The last drawn frame decides whether this is a catch. Advancing the clock
            // here can finish a flick before the user has seen the final rows.
            const bool caught = moving();
            frame(now, first);
            motion_ = caught ? Motion::Caught : Motion::Still;
            velocity_ = 0;
            max_ = std::max(0, count - ListTable::kVisible);
            start_ = first * pitch + offset_;
            pressed_ = first + static_cast<int>((y - area.y) / pitch);
            downX_ = e.x;
            downY_ = e.y;
            sideways_ = false;
            lastY_ = y;
            lastMs_ = now;
            return true;
        }
        if (pressed_ < 0)
            return false;
        // Keep a 20-pixel vertical swipe responsive on a 47.5-pixel row. A sideways
        // swipe can cancel a tap, but must never turn vertical jitter into a flick.
        constexpr int dragPixels = 20;
        const int dy = e.y - downY_;
        if (std::abs(dy) >= dragPixels)
            motion_ = Motion::Dragging;
        else if (! moving())
            sideways_ |= std::abs(e.x - downX_) * touch::kToCanvas >= touch::kTapSlop;
        if (motion_ == Motion::Dragging)
        {
            const double elapsed = now - lastMs_;
            if (y != lastY_ && elapsed > 0)
            {
                const auto speed = (lastY_ - y) / static_cast<float>(std::max(elapsed, 8.0));
                velocity_ = std::clamp(0.35f * velocity_ + 0.65f * speed, -3.0f, 3.0f);
                lastY_ = y;
                lastMs_ = now;
            }
            place(start_ - dy * touch::kToCanvas, first);
        }
        if (e.value != touch::kUp)
            return true;
        const int row = pressed_;
        pressed_ = -1;
        if (! moving())
        {
            if (! sideways_ && row < count && contains(area, x, y))
                tap(row, row == first + static_cast<int>((y - area.y) / pitch));
            return true;
        }
        if (now - lastMs_ > 75 || reduceMotion || std::abs(velocity_) < 0.35f)
            velocity_ = 0;
        start_ = first * pitch + offset_;
        target_ = std::clamp(static_cast<int>(std::lround((start_ + velocity_ * 100) / pitch)), 0, max_);
        since_ = now;
        duration_ = 100.0 + 65.0 * std::abs(static_cast<double>(velocity_));
        if (! reduceMotion && std::abs(target_ * pitch - start_) > 0.5f)
            motion_ = Motion::Settling;
        else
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
    int downX_ = 0, downY_ = 0;
    enum class Motion { Still, Caught, Dragging, Settling };
    Motion motion_ = Motion::Still;
    bool sideways_ = false;
    float start_ = 0, lastY_ = 0, velocity_ = 0, offset_ = 0;
    double since_ = 0, duration_ = 0, lastMs_ = 0;
};
} // namespace gui
