// Four live shortcuts above the settings categories. The selector and SHIFT+turn
// move across the same three rows as touch. BACK restores the chosen tile.
#include "gui/screens/utility/Categories.h"

#include "gui/core/Layout.h"
#include "gui/core/Touch.h"
#include "gui/core/UiState.h"
#include "gui/screens/Screens.h"
#include "gui/theme/CloudPop.h"
#include "gui/theme/Draw.h"

#include <algorithm>
#include <map>
#include <string_view>

namespace gui::screens::utility
{
namespace
{
namespace tk = ::gui::tokens;
namespace L = layout;
using Kind = hal::ControlEvent::Kind;

constexpr float kX = 16, kTitleW = 1248, kGridY = 152, kTileW = 300, kTileH = 168, kGap = 16, kIcon = 48;
struct Shortcut
{
    std::string_view id, title, hint;
};
constexpr Shortcut kShortcuts[] = {
    {"mixer.cue", "HP / LINK CUE", "Headphone mix"},
    {"xfader", "CROSSFADER", "Curve and decks"},
    {"mixer.line", "IN 1-2", "Replace or add input"},
    {"mixer.sync", "SYNC I/O", "Live clock and MIDI"},
};
constexpr int kColumns = static_cast<int>(std::size(kShortcuts));
constexpr int kCount = kColumns + static_cast<int>(std::size(kCategories));

std::map<const void*, int>& memory()
{
    static std::map<const void*, int> m; // rt-ok: message thread
    return m;
}

RectF tile(int i) noexcept
{
    const auto col = static_cast<float>(i % kColumns), row = static_cast<float>(i / kColumns);
    const float x = kX + col * (kTileW + kGap);
    if (i < kColumns)
        return {x, kGridY, kTileW, 88};
    return {x, kGridY + 88 + kGap + (row - 1) * (kTileH + kGap), kTileW, kTileH};
}

class HubBody final : public Widget
{
public:
    HubBody(const BodyArgs& a) : host_(a.host)
    {
        if (host_ == nullptr)
            return;
        if (auto it = memory().find(host_); it != memory().end())
            focus_ = std::clamp(it->second, 0, kCount - 1);
    }
    ~HubBody() override
    {
        if (host_ != nullptr)
            memory()[host_] = focus_;
    }

    RectF bounds() const noexcept override { return {kX, L::contentTop, kTitleW, L::contentH}; }

    void build(DrawList& dl, const UiContext& ctx) const override
    {
        const auto& p = ctx.palette;
        if (p.cloudPop)
        {
            theme::cloud::Panels panels;
            for (int i = 0; i < kCount; ++i)
            {
                const auto r = tile(i);
                panels.add(r, theme::cloudPadRadius);
                if (i >= kColumns)
                    panels.add({r.x + r.w / 2 - 38, r.y + 5, 76, 76}, 38);
            }
            panels.draw(dl, p.onAccent);
        }
        for (int i = 0; i < kCount; ++i)
        {
            const auto r = tile(i);
            const bool focused = i == focus_;
            draw::panelFace(dl, p, r, focused ? p.surface3 : p.surface2, tk::radiusL, focused);
            if (focused)
                draw::focusRing(dl, p, r, tk::radiusL);
            const float centre = r.x + r.w / 2;
            if (i < kColumns)
            {
                const auto& shortcut = kShortcuts[static_cast<std::size_t>(i)];
                dl.text(centre, CapMid{r.y + 29}, Align::Centre, TextStyleId::BodyStrong, p.accent, shortcut.title);
                dl.text(centre, CapMid{r.y + 61}, Align::Centre, TextStyleId::Label, p.text2, shortcut.hint);
                continue;
            }
            const auto& c = kCategories[static_cast<std::size_t>(i - kColumns)];
            glyph::draw(dl, c.icon, centre - kIcon / 2, r.y + 19, kIcon, focused ? p.accent : p.text1);
            dl.text(centre, CapMid{r.y + 96}, Align::Centre, TextStyleId::Title, p.text1, c.title);
            dl.text(centre, CapMid{r.y + 136}, Align::Centre, TextStyleId::Label, p.text2, c.summary);
        }
    }

    bool handle(const hal::ControlEvent& e, UiContext&) override
    {
        if (host_ == nullptr)
            return false;
        if (e.control == hal::Control::Selector && e.kind == Kind::Turn)
        {
            const int step = host_->state().shift ? kColumns : 1;
            focus_ = std::clamp(focus_ + e.value * step, 0, kCount - 1);
            return true;
        }
        if (e.control == hal::Control::SelectorPush && e.kind == Kind::Press)
        {
            openFocused();
            return true;
        }
        if (touch::isTouch(e) && e.value == touch::kDown)
        {
            const float x = touch::x(e), y = touch::y(e);
            for (int i = 0; i < kCount; ++i)
                if (const auto r = tile(i); x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
                {
                    focus_ = i;
                    openFocused();
                    return true;
                }
            return false;
        }
        return false;
    }

private:
    void openFocused()
    {
        memory()[host_] = focus_;
        host_->open(focus_ < kColumns ? kShortcuts[static_cast<std::size_t>(focus_)].id
                                     : kCategories[static_cast<std::size_t>(focus_ - kColumns)].id);
    }

    ScreenHost* host_;
    int focus_ = kColumns;
};
} // namespace

std::unique_ptr<Widget> makeSettingsHub(const ScreenSpec&, const BodyArgs& a)
{
    return std::make_unique<HubBody>(a);
}

void forgetHubFocus() noexcept
{
    memory().clear();
}
} // namespace gui::screens::utility
