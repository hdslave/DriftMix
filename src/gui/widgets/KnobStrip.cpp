#include "gui/widgets/KnobStrip.h"

#include "base/Limits.h"

#include "gui/core/Layout.h"
#include "gui/core/PerformanceLayout.h"
#include "gui/core/Timing.h"
#include "gui/theme/CloudPop.h"
#include "gui/theme/Draw.h"
#include "gui/theme/Noir.h"

#include <algorithm>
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
    if (p.noir || p.driftos || p.cloudPop || y < top || y >= L::performance::actionBottom || ! model_.actionsBesideTab)
        return false;
    const int row = static_cast<int>(std::round((y - top) / px));
    return x < buttonEdge(model_.deckTabWidth, row);
}

void KnobStrip::build(DrawList& dl, const UiContext& ctx) const
{
    const auto& p = ctx.palette;
    const float tabY = bounds().y;
    const bool labelOnly = p.cloudPop && std::none_of(model_.columns.begin(), model_.columns.end(),
                                                     [](const auto& c) { return c.spec != nullptr; });
    if (labelOnly && model_.stepHeld <= 0 && model_.tab.empty())
        return;
    // On HOME the tab ends above the knob captions in every theme.
    const float tabBottom = model_.console ? L::columnTop : tabY + L::tabH;
    const float tabHeight = tabBottom - tabY;
    const bool deck = model_.deckTabWidth > 0;
    const float tabWidth = deck ? model_.deckTabWidth : model_.browse ? 168.0f : L::tabTopW;
    const float stripTop = deck ? tabBottom : model_.browse ? L::columnTop : L::stripY;
    const RectF strip{0, stripTop, L::canvasW, L::canvasH - stripTop};
    if (p.driftos) // one continuous wash behind all six readouts
        theme::drawKnobWash(dl, strip);
    else if (p.cloudPop)
        theme::cloud::drawStrip(dl, p.onAccent, labelOnly, deck || model_.browse);
    else
        dl.fill(strip, p.noir || (p.classic && ! p.outlined) ? p.bg : p.surface1);
    if (! p.noir && ! p.cloudPop)
        draw::hline(dl, 0, L::canvasW, model_.borderBelowTab && ! model_.browse ? tabBottom : stripTop,
                    model_.borderBelowTab ? p.surface2 : p.border);

    const bool step = model_.stepHeld > 0;
    const bool plain = p.driftos || p.noir || p.cloudPop;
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
    if (labelOnly)
    {
        constexpr auto face = theme::cloud::stripLabel;
        constexpr float width = face.w - face.h;
        const auto style = fitStyle(ctx.measure, {TextStyleId::Title, TextStyleId::BodyStrong, TextStyleId::Caption},
                                    label, width);
        dl.text(face.x + face.w / 2, CapMid{face.y + face.h / 2}, Align::Centre, style,
                step ? p.mod : p.text1, label, noir::tracking(ctx, style, label, width));
        return;
    }
    // Only Cloud Pop centres the console's DECK label under the plug key.
    const bool underPlug = p.cloudPop && model_.console && ! step && label.starts_with("DECK ");
    constexpr float plugCentre = (L::performance::left.front() + L::performance::sideWidth / 2.0f) * px;
    const float room = tabWidth - 2 * tk::space[4];
    const auto style = fitStyle(ctx.measure, {TextStyleId::Label, TextStyleId::Caption}, label, room);
    const float x0 = underPlug ? plugCentre : p.noir ? L::padSlotA.x : tk::space[4];
    const float mid = tabY + (p.noir && ! model_.console ? 6.4f : tabHeight / 2);
    const float tracking = noir::tracking(ctx, style, label, room);
    if (p.cloudPop && ! label.empty())
    {
        // The deck name crosses the bright edge of the glass on the performance pages.
        const float width = ctx.measure ? std::min(room, ctx.measure(style, label)) : room;
        const float left = underPlug ? x0 - width / 2 : x0;
        dl.fill({left - 5 * px, tabY, width + 10 * px, tabHeight},
                theme::withOpacity(p.surface1, 0.88f), tabHeight / 2);
    }
    dl.text(x0, CapMid{mid}, underPlug ? Align::Centre : Align::Left, style,
            plain ? (step ? p.mod : p.text2) : (step ? p.onAccent : p.text1),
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
        if (p.cloudPop)
        {
            dl.fill({x - 0.8f, L::columnTop + 5, 1.6f, L::columnH - 25},
                    theme::withOpacity(group ? p.borderStrong : p.border, group ? 0.72f : 0.32f), 0.8f);
            continue;
        }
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
