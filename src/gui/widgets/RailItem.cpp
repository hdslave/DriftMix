#include "gui/widgets/RailItem.h"

#include "gui/core/Layout.h"
#include "gui/core/UiState.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/DeckTransport.h"
#include "gui/widgets/OptionSelector.h"
#include "gui/widgets/Toggle.h"

#include <algorithm>

namespace gui
{
RectF RailItem::bounds() const noexcept
{
    return layout::railItem(index_, compact_, width_);
}

void RailItem::build(DrawList& dl, const UiContext& ctx) const
{
    if (spec_ == nullptr || spec_->label.empty()) // an empty label is a hole (ui/shell/RailOwner.h)
        return;
    const auto r = bounds();
    switch (spec_->kind)
    {
    case RailItemSpec::Kind::Button:
        if (state_.cancelProgress >= 0)
        {
            const auto& p = ctx.palette;
            const int percent = std::clamp(state_.cancelProgress, 0, 100);
            draw::controlFace(dl, p, r, state_.pressed ? p.surface3 : p.surface2, tokens::radiusS, state_.focused);
            // Fill the button face behind a single, stationary label. Tint keeps the
            // text legible as the leading edge passes through it in every theme.
            if (percent > 0)
            {
                constexpr float px = 1.6f;
                const float inset = p.noir ? 0.0f : px;
                const float width = (r.w - 2 * inset) * static_cast<float>(percent) / 100;
                const RectF fill {r.x + inset, r.y + inset, width, r.h - 2 * inset};
                dl.fill(fill, theme::withOpacity(p.accent, 0.5f));
                dl.fill({fill.x + width - px, fill.y, px, fill.h}, p.accent);
            }
            FixedText<24> text;
            text.format("CANCEL   %d%%", percent);
            const auto style = controlLabelStyle(ctx, "CANCEL   100%", r.w);
            dl.text(r.x + r.w / 2, CapMid{r.y + r.h / 2}, Align::Centre, style, p.text1, text.view());
            if (state_.focused)
                draw::focusRing(dl, p, r, tokens::radiusS);
        }
        else if (state_.transport)
            deckTransport(dl, ctx, r, ! state_.disabled, state_.on, state_.focused, spec_->label);
        else
            Button::draw(dl, ctx, r, {spec_->label, ButtonStyle::Plain, state_.disabled, state_.pressed, state_.focused});
        break;
    case RailItemSpec::Kind::Toggle:
        Toggle::draw(dl, ctx, r,
                     {spec_->label, state_.on, state_.disabled, state_.pressed, state_.focused, state_.onColour});
        break;
    case RailItemSpec::Kind::Option:
        OptionSelector::draw(dl, ctx, r, {spec_->label, state_.value, state_.disabled, state_.pressed, state_.focused});
        break;
    }
}
} // namespace gui
