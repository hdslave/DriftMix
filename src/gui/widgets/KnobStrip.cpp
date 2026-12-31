#include "gui/widgets/KnobStrip.h"

#include "base/Limits.h"

#include "gui/core/Layout.h"
#include "gui/core/PerformanceLayout.h"
#include "gui/core/Timing.h"
#include "gui/theme/Draw.h"
#include "gui/theme/Noir.h"

#include <cmath>
#include <cstdio>

namespace gui
{
namespace
{
namespace tk = ::gui::tokens;
namespace L = layout;
constexpr float px = L::performance::px;
constexpr float tabLift = 5 * px;

// Each native row advances both edges one pixel. Leave three clear pixels between tab and key.
constexpr float buttonEdge(float tabWidth, int row) noexcept
{
    return tabWidth + static_cast<float>(row + 4) * px;
}
} // namespace

KnobStrip::KnobStrip() noexcept = default;

RectF KnobStrip::bounds() const noexcept
{
    const float top = model_.console ? L::performance::consoleTabY : L::stripY - (model_.borderBelowTab ? tabLift : 0);
    return {0, top, L::canvasW, L::canvasH - top};
}

bool KnobStrip::inDeckCorner(float x, float y, const tokens::Palette& p) const noexcept
{
    const float top = bounds().y;
    if (p.noir || p.driftos || y < top || y >= L::performance::actionBottom || ! model_.actionsBesideTab)
        return false;
    const int row = static_cast<int>(std::round((y - top) / px));
    return x < buttonEdge(model_.deckTabWidth, row);
}

void KnobStrip::build(DrawList& dl, const UiContext& ctx) const
{
    const auto& p = ctx.palette;
    const float tabY = bounds().y;
    // On HOME the tab ends above the knob captions in every theme.
    const float tabBottom = model_.console ? L::columnTop : tabY + L::tabH;
    const float tabHeight = tabBottom - tabY;
    const bool deck = model_.deckTabWidth > 0;
    const float tabWidth = deck ? model_.deckTabWidth : model_.browse ? 168.0f : L::tabTopW;
    const float stripTop = deck ? tabBottom : model_.browse ? L::columnTop : L::stripY;
    const RectF strip{0, stripTop, L::canvasW, L::canvasH - stripTop};
    if (p.driftos) // one continuous wash behind all six readouts
        theme::drawKnobWash(dl, strip);
    else
        dl.fill(strip, p.noir || (p.classic && ! p.outlined) ? p.bg : p.surface1);
    if (! p.noir)
        draw::hline(dl, 0, L::canvasW, model_.borderBelowTab && ! model_.browse ? tabBottom : stripTop,
                    model_.borderBelowTab ? p.surface2 : p.border);

    const bool step = model_.stepHeld > 0;
    const bool plain = p.driftos || p.noir;
    if (! plain)
    {
        const auto fill = step ? p.mod : p.surface2;
        dl.fill({0, tabY, tabWidth, tabHeight}, fill);
        if (deck)
        {
            // On Waves the tab cuts the next key diagonally. On HOME it sits below the entire row.
            const DrawList::Together slope(dl);
            for (int row = 0; row < static_cast<int>(std::round(tabHeight / px)); ++row)
            {
                const float y = tabY + static_cast<float>(row) * px;
                const float edge = buttonEdge(tabWidth, row);
                dl.fill({tabWidth, y, edge - 3 * px - tabWidth, px}, fill);
                if (model_.actionsBesideTab && y < L::performance::actionBottom)
                {
                    dl.fill({edge - 3 * px, y, 3 * px, px}, p.bg);
                    dl.fill({edge, y, px, px}, p.border);
                }
            }
        }
        else
            for (int k = 0; k < static_cast<int>(L::tabH) / 2; ++k)
                dl.fill({tabWidth, tabY + 2.0f * static_cast<float>(k), 2.0f * static_cast<float>(k) + 1.0f, 2},
                        fill);
    }
    char tab[16]; // lint-ok: a text buffer ("STEP 16")
    std::string_view label = model_.tab;
    if (step)
    {
        const int n = std::snprintf(tab, sizeof tab, "STEP %d", model_.stepHeld);
        label = std::string_view(tab, static_cast<std::size_t>(n > 0 ? n : 0));
    }
    // On plain strips the label sits directly on the surface.
    const float room = tabWidth - 2 * tk::space[4];
    const auto style = fitStyle(ctx.measure, {TextStyleId::Label, TextStyleId::Caption}, label, room);
    const float x0 = p.noir ? L::padSlotA.x : tk::space[4];
    const float mid = tabY + (p.noir ? 6.4f : tabHeight / 2);
    const float tracking = noir::tracking(ctx, style, label, room);
    dl.text(x0, CapMid{mid}, Align::Left, style, plain ? (step ? p.mod : p.text2) : (step ? p.onAccent : p.text1),
            label, tracking);
    if (p.noir)
    {
        // The caption and the rule share one axis, inset equally from both display edges.
        const float width = ctx.measure ? spacedTextWidth(ctx.measure, style, label, tracking) : room;
        const float left = label.empty() ? x0 : x0 + width + tk::space[4];
        const float right = model_.browse || deck ? tabWidth : L::canvasW - x0;
        if (left < right)
            dl.fill({left, mid - 0.8f, right - left, 1.6f}, p.border);
    }

    for (int n = 1; n < base::kKnobs; ++n)
    {
        const bool group = model_.groupMask & (1u << n);
        if (p.noir && ! group)
            continue;
        // The divider follows the same boundary as columnAt().
        if (! model_.columns[n - 1].spec || ! model_.columns[n].spec)
            continue;
        const float x = L::columnX(n);
        draw::vline(dl, x, L::separatorY0, L::separatorY1 - 12, p.bg);
        draw::vline(dl, x + 1.6f, L::separatorY0, L::separatorY1 - 12, group ? p.borderStrong : p.border);
    }
    for (int n = 0; n < base::kKnobs; ++n)
    {
        const auto i = static_cast<std::size_t>(n);
        ParamColumn::draw(dl, ctx, n, model_.columns[i], motion_ ? &numbers_[i] : nullptr);
    }
}

void KnobStrip::enableNumberMotion(bool enabled, std::uint16_t scope)
{
    if (motion_ && (! enabled || scope != scope_))
        for (auto& number : numbers_)
            number.reset();
    motion_ = enabled;
    scope_ = scope;
}

bool KnobStrip::dirty(double nowMs) const
{
    return nowMs - lastTouchMs < timing::recentlyTouchedMs + 20 ||
           (motion_ && std::any_of(numbers_.begin(), numbers_.end(), [](const auto& n) { return n.dirty(); }));
}

int KnobStrip::columnAt(float x, float y) const noexcept
{
    if (y < L::stripY + L::tabH || y >= L::canvasH || x < L::columnX0)
        return -1;
    const int n = static_cast<int>((x - L::columnX0) / L::columnW);
    return n >= 0 && n < base::kKnobs ? n : -1;
}
} // namespace gui
