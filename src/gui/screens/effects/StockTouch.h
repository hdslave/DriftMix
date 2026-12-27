// The STOCK picker's performance controls. Column numbers are the displayed axes, not DSP parameter indices.
#pragma once

#include "gui/core/ScreenHost.h"
#include "gui/core/UiState.h"
#include "gui/screens/effects/FxView.h"

namespace gui::screens
{
class StockTouch
{
public:
    void bind(const FxSlotView&, RectF plot);
    bool down(ScreenHost&, const FxSlotView&, bool shifted, float x, float y);
    bool move(ScreenHost&, float x, float y);
    void end() { drag_ = {}; }
    bool active() const { return drag_.gesture != 0; }
    bool owns(std::string_view key) const;
    bool current(ScreenHost&) const;

    struct Axis
    {
        const ColumnSpec* spec = nullptr;
        float value = 0, heard = 0; // base or lock in display units, live position normalised
        bool locked = false;
        std::string_view label;
    };
    using Axes = std::array<Axis, base::kKnobs>;
    void hint(DrawList&, const UiContext&, float right, float mid, std::uint32_t ink) const;
    void draw(DrawList&, const UiContext&, const Axes&, std::uint32_t ink) const;

private:
    struct Pair
    {
        int x = -1, y = -1; // y absent: a single horizontal fader
    };
    struct Stroke
    {
        std::uint64_t gesture = 0;
        std::uint32_t popup = 0;
        int pattern = 0;
        bool shift = false;
        base::StepMask steps{};
        std::array<FixedText<64>, 2> key{};
        std::array<float, 2> start{};
        std::array<bool, 2> moved{};
        float x = 0, y = 0, width = 0;
        int group = -1;
    };
    RectF tab(int i) const;
    RectF field(int i) const;
    std::array<Pair, 3> pairs_{};
    RectF plot_{};
    int count_ = 0, selected_ = 0;
    bool pads_ = false;
    Stroke drag_{};
};
} // namespace gui::screens
