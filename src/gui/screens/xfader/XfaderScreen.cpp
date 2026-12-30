// Four performance decks, with per-pattern groups and a centred unity position.
#include "gui/screens/xfader/XfaderView.h"

#include "base/Limits.h"
#include "base/Crossfade.h"
#include "gui/core/Layout.h"
#include "gui/core/Owners.h"
#include "gui/core/Touch.h"
#include "gui/core/UiState.h"
#include "gui/screens/Screens.h"
#include "gui/screens/TrackInfo.h"
#include "gui/theme/Draw.h"
#include "gui/theme/Theme.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace gui::screens
{
namespace
{
namespace tk = ::gui::tokens;
namespace L = layout;
using Kind = hal::ControlEvent::Kind;

constexpr RectF kGroups{16, 152, 760, 232}, kSide{792, 152, 472, 232}, kFader{16, 400, 1248, L::contentBottom - 400};
constexpr float kChipX0 = 32, kChipPitch = 184, kChipW = 176, kChipH = 104;
constexpr RectF kBoxes[3] = {{808, 168, 140, 96}, {960, 168, 140, 96}, {1112, 168, 140, 96}};
constexpr RectF kAutoCard{808, 280, 444, 88};
// The fader: a shorter travel centred in the panel (a finger crosses it quickly), A and B buttons at its ends.
constexpr float kGrooveLen = 488, kGrooveY = 536, kHandleW = 52, kHandleH = 104;
constexpr float kGrooveX0 = 640 - kGrooveLen / 2, kGrooveX1 = 640 + kGrooveLen / 2;
constexpr float kSideW = 136, kSideH = 132, kSideGap = kHandleW / 2 + 32;
constexpr RectF kButtonA{kGrooveX0 - kSideGap - kSideW, kGrooveY - kSideH / 2, kSideW, kSideH};
constexpr RectF kButtonB{kGrooveX1 + kSideGap, kGrooveY - kSideH / 2, kSideW, kSideH};
constexpr RectF kEnableButton{1082, 406, 166, 56}; // XFADER ON / OFF (kept), the panel's top right
constexpr RectF kStripButton{902, 406, 168, 56};   // TOUCH STRIP OFF / XFADE (kept), before it
static_assert(kEnableButton.y + kEnableButton.h < kButtonB.y);
constexpr RectF kFaderTouch{kGrooveX0 - kSideGap + 8, kGrooveY - kSideH / 2, kGrooveLen + 2 * kSideGap - 16, kSideH};
constexpr RectF curveKey(int i) { return {32 + static_cast<float>(i) * 244, 328, 236, 48}; }

RectF chip(int t) noexcept
{
    return {kChipX0 + kChipPitch * static_cast<float>(t), 216, kChipW, kChipH};
}

class XfaderPanel final : public Widget
{
public:
    explicit XfaderPanel(const BodyArgs& a) : host_(a.host)
    {
        if (host_ != nullptr) // opened: the crossfader acts from now on (it starts centred)
            host_->values().set("xf.engage", 0, 1.0f);
    }

    RectF bounds() const noexcept override { return {16, L::contentTop, 1248, L::contentH}; }

    void build(DrawList& dl, const UiContext& ctx) const override
    {
        if (host_ == nullptr)
            return;
        drawGroups(dl, ctx);
        drawSide(dl, ctx);
        drawFader(dl, ctx);
    }

    bool dirty(double) const override
    {
        const auto* v = view();
        if (v == nullptr)
            return false;
        const bool changed = drawnCurve_ != static_cast<int>(get("xf.curve")) || v->pos != drawnPos_ || v->groupB != drawnGroups_ || v->autoRunning != drawnAuto_ ||
                             v->enabled != drawnEnabled_ || (get("xf.strip") >= 0.5f) != drawnStrip_ ||
                             v->autoProgress != drawnProgress_ || v->pattern != drawnPattern_;
        return changed;
    }

    bool handle(const hal::ControlEvent& e, UiContext&) override
    {
        if (host_ == nullptr)
            return false;
        if (e.control == hal::Control::Selector && e.kind == Kind::Turn)
        {
            setPos(std::round(get("xf.pos")) + static_cast<float>(e.value));
            return true;
        }
        if (e.control == hal::Control::SelectorPush && e.kind == Kind::Press)
        {
            toggleAuto();
            return true;
        }
        if (! touch::isTouch(e))
            return false;
        const float x = touch::x(e), y = touch::y(e);
        if (dragging_ && (e.value == touch::kDrag || e.value == touch::kUp))
        {
            setPos(posAt(x));
            if (e.value == touch::kUp)
                dragging_ = false;
            return true;
        }
        if (e.value != touch::kDown)
            return false;
        for (int i = 0; i < 3; ++i)
            if (contains(curveKey(i), x, y))
            {
                set("xf.curve", static_cast<float>(i));
                return true;
            }
        if (contains(kStripButton, x, y)) // TOUCH STRIP: the strip moves the fader (or not)
        {
            set("xf.strip", get("xf.strip") >= 0.5f ? 0.0f : 1.0f);
            return true;
        }
        if (contains(kEnableButton, x, y)) // XFADER ON / OFF
        {
            const auto* v = view();
            set("xf.enabled", v != nullptr && v->enabled ? 0.0f : 1.0f);
            return true;
        }
        if (const auto* v = view(); v != nullptr && ! v->enabled && contains(kFader, x, y))
            return true; // OFF: the veiled fader takes no taps
        if (contains(kButtonA, x, y) || contains(kButtonB, x, y)) // a tap jumps to that side
        {
            setPos(contains(kButtonA, x, y) ? 0.0f : 100.0f);
            return true;
        }
        if (contains(kFaderTouch, x, y))
        {
            dragging_ = true;
            setPos(posAt(x));
            return true;
        }
        for (int t = 0; t < base::kDecks; ++t)
            if (contains(chip(host_->state().deckOrder.slotOf(t + 1) - 1), x, y))
            {
                const auto* v = view();
                if (v != nullptr && v->toggle)
                    v->toggle(t);
                return true;
            }
        if (contains(kAutoCard, x, y))
        {
            toggleAuto();
            return true;
        }
        return contains(bounds(), x, y);
    }


private:
    const XfaderView* view() const { return host_ != nullptr ? host_->viewAs<XfaderView>(kXfaderView) : nullptr; }
    float get(std::string_view key) const { return host_->values().get(key, 0); }
    void set(std::string_view key, float v) { host_->values().set(key, 0, v); }
    void setPos(float p) { set("xf.pos", std::clamp(p, 0.0f, 100.0f)); }
    static float posAt(float x) noexcept
    {
        return std::round(std::clamp((x - kGrooveX0) / (kGrooveX1 - kGrooveX0), 0.0f, 1.0f) * 100.0f);
    }
    void toggleAuto()
    {
        const auto* v = view();
        set("xf.auto", v != nullptr && v->autoRunning ? 0.0f : 1.0f);
    }
    float pos01() const
    {
        const auto* v = view();
        return v != nullptr ? std::clamp(v->pos, 0.0f, 1.0f) : get("xf.pos") / 100.0f;
    }
    static std::string_view db(float gain, char* buf, std::size_t n) noexcept
    {
        const int w = gain <= 1e-4f ? std::snprintf(buf, n, "-inf dB")
                                    : std::snprintf(buf, n, "%.1f dB", static_cast<double>(20.0f * std::log10(gain)));
        return {buf, static_cast<std::size_t>(std::clamp(w, 0, static_cast<int>(n) - 1))};
    }
    std::string_view valueText(std::string_view key, char* buf, std::size_t n) const
    {
        const auto* spec = host_->values().spec(key);
        if (spec == nullptr || spec->format == nullptr)
            return "--";
        const int w = spec->format(nullptr, get(key), buf, static_cast<int>(n));
        return {buf, static_cast<std::size_t>(std::clamp(w, 0, static_cast<int>(n) - 1))};
    }

    void drawGroups(DrawList& dl, const UiContext& ctx) const
    {
        const auto& p = ctx.palette;
        const auto* v = view();
        drawnGroups_ = v != nullptr ? v->groupB : 0;
        drawnPattern_ = v != nullptr ? v->pattern : 0;
        dl.fill(kGroups, p.surface1, tk::radiusM);
        drawnCurve_ = static_cast<int>(get("xf.curve"));
        constexpr std::string_view curves[] = {"FULL CENTRE", "EQUAL POWER", "CUT"};
        for (int i = 0; i < 3; ++i)
        {
            const auto key = curveKey(i);
            const bool on = drawnCurve_ == i;
            dl.fill(key, on ? theme::withOpacity(p.accent, 0.20f) : p.surface2, tk::radiusS);
            dl.text(key.x + key.w / 2, CapMid{key.y + key.h / 2}, Align::Centre,
                    TextStyleId::Label, on ? p.accent : p.text2, curves[i]);
        }
        dl.text(32, CapMid{184}, Align::Left, TextStyleId::Label, p.text2, "TAP A DECK TO SWITCH SIDES");
        for (int t = 0; t < base::kDecks; ++t)
        {
            const auto r = chip(host_->state().deckOrder.slotOf(t + 1) - 1);
            const bool b = v != nullptr && ((v->groupB >> t) & 1u) != 0;
            const auto ink = b ? p.warn : p.accent;
            dl.fill(r, p.surface2, tk::radiusS);
            const RectF num{r.x + 8, r.y + 8, 30, 26}, badge{r.x + 100, r.y + 8, 68, 34};
            dl.fill(num, theme::trackIndicator(p, padColour(*host_, t + 1)), tk::radiusXs); // its PAD COLOR
            char n[4];
            std::snprintf(n, sizeof n, "%d", t + 1);
            dl.text(num.x + num.w / 2, CapMid{num.y + num.h / 2}, Align::Centre, TextStyleId::Label, theme::trackLabelInk(p), n);
            dl.fill(badge, theme::withOpacity(ink, 0.15f), tk::radiusXs);
            dl.stroke(badge, ink, 1, tk::radiusXs);
            dl.text(badge.x + badge.w / 2, CapMid{badge.y + badge.h / 2}, Align::Centre, TextStyleId::Label, ink,
                    b ? "B" : "A");
            const auto& s = host_->state().tracks[static_cast<std::size_t>(t)];
            const auto name = s.name.empty() ? std::string_view("--") : s.name;
            // A track name, as on HOME: SCROLL NAMES ON clips and scrolls it, OFF shortens it in the middle.
            TrackTile::drawName(dl, ctx, r.x + 8, r.y + 62, r.w - 16, TextStyleId::Label,
                                s.hasContent ? p.text1 : p.text3, name);
            const float g = v != nullptr ? std::clamp(v->gain[static_cast<std::size_t>(t)], 0.0f, 1.0f) : 0.0f;
            dl.fill({r.x + 8, r.y + 86, r.w - 16, 4}, p.surface3, 2);
            if (g > 0.0f)
                dl.fill({r.x + 8, r.y + 86, std::max(4.0f, (r.w - 16) * g), 4}, ink, 2);
        }
    }

    void drawSide(DrawList& dl, const UiContext& ctx) const
    {
        const auto& p = ctx.palette;
        const auto* v = view();
        dl.fill(kSide, p.surface1, tk::radiusM);
        const struct
        {
            std::string_view caption, key;
            bool b;
        } boxes[] = {{"HPF \xC2\xB7 GROUP A", "xf.hpA", false},
                     {"HPF \xC2\xB7 GROUP B", "xf.hpB", true},
                     {"AUTO LENGTH", "xf.autoLen", false}};
        for (int i = 0; i < 3; ++i)
        {
            const auto r = kBoxes[i];
            dl.fill(r, p.surface2, tk::radiusS);
            dl.text(r.x + 12, r.y + 20, Align::Left, TextStyleId::Caption, p.text2, boxes[i].caption);
            char buf[24];
            const auto text = valueText(boxes[i].key, buf, sizeof buf);
            const bool hp = i < 2;
            const auto ink = ! hp ? p.text1 : boxes[i].b ? p.warn : p.accent;
            dl.text(r.x + 12, r.y + 54, Align::Left, TextStyleId::Value, hp && text == "OFF" ? p.text2 : ink, text);
            if (hp) // the group's resonance under its cutoff
            {
                char res[24];
                const auto rt = valueText(boxes[i].b ? "xf.resB" : "xf.resA", res, sizeof res);
                char line[32];
                std::snprintf(line, sizeof line, "RES %.*s", static_cast<int>(rt.size()), rt.data());
                dl.text(r.x + 12, r.y + 80, Align::Left, TextStyleId::Caption, p.text2, line);
            }
        }
        const bool running = v != nullptr && v->autoRunning;
        drawnAuto_ = running;
        drawnProgress_ = v != nullptr ? v->autoProgress : 0.0f;
        const float target = v != nullptr ? (running ? v->autoTarget : (pos01() < 0.5f ? 1.0f : 0.0f)) : 1.0f;
        const auto ink = target >= 0.5f ? p.warn : p.accent;
        dl.fill(kAutoCard, running ? theme::withOpacity(ink, 0.15f) : p.surface2, tk::radiusS);
        dl.stroke(kAutoCard, running ? ink : p.border, running ? 2.0f : 1.0f, tk::radiusS);
        dl.text(kAutoCard.x + 20, kAutoCard.y + 28, Align::Left, TextStyleId::Title, running ? ink : p.text1,
                target >= 0.5f ? "AUTO \xE2\x86\x92 B" : "AUTO \xE2\x86\x92 A");
        const RectF bar{kAutoCard.x + 252, kAutoCard.y + 24, 176, 8};
        dl.fill(bar, p.surface3, 4);
        if (running)
            dl.fill({bar.x, bar.y, std::max(8.0f, bar.w * std::clamp(v->autoProgress, 0.0f, 1.0f)), bar.h}, ink, 4);
        char line[72];
        const double beats = v != nullptr ? v->autoBeats : 4;
        if (running)
            std::snprintf(line, sizeof line, "%g BEATS LEFT   /   TAP TO STOP",
                          std::ceil(beats * (1.0 - std::clamp(static_cast<double>(v->autoProgress), 0.0, 1.0))));
        else
            std::snprintf(line, sizeof line, "%g BEAT%s   /   TAP TO START", beats, beats == 1 ? "" : "S");
        dl.text(kAutoCard.x + 20, kAutoCard.y + 62, Align::Left, TextStyleId::Caption, p.text2, line);
    }

    void drawFader(DrawList& dl, const UiContext& ctx) const
    {
        const auto& p = ctx.palette;
        const auto* v = view();
        const float pos = pos01();
        drawnPos_ = v != nullptr ? v->pos : 0.0f;
        dl.fill(kFader, p.surface1, tk::radiusM);
        dl.text(32, 434, Align::Left, TextStyleId::Caption, p.text2, "CROSSFADER");
        const bool enabled = v == nullptr || v->enabled;
        drawnEnabled_ = enabled;
        dl.fill(kEnableButton, enabled ? theme::withOpacity(p.accent, 0.18f) : p.surface2, tk::radiusS);
        dl.stroke(kEnableButton, enabled ? p.accent : p.borderStrong, 1, tk::radiusS);
        dl.text(kEnableButton.x + kEnableButton.w / 2, CapMid{kEnableButton.y + kEnableButton.h / 2}, Align::Centre,
                TextStyleId::Label, enabled ? p.accent : p.text2, enabled ? "XFADER ON" : "XFADER OFF");
        const bool strip = get("xf.strip") >= 0.5f;
        drawnStrip_ = strip;
        dl.fill(kStripButton, strip ? theme::withOpacity(p.accent, 0.18f) : p.surface2, tk::radiusS);
        dl.stroke(kStripButton, strip ? p.accent : p.borderStrong, 1, tk::radiusS);
        dl.text(kStripButton.x + kStripButton.w / 2, CapMid{kStripButton.y + kStripButton.h / 2}, Align::Centre,
                TextStyleId::Label, strip ? p.accent : p.text2, strip ? "STRIP XFADE" : "STRIP OFF");
        dl.text(kStripButton.x - 16, 434, Align::Right, TextStyleId::Caption, p.text2,
                "DRAG \xC2\xB7 TAP A / B \xC2\xB7 KNOB 1");
        const float ga = base::crossfadeGain(1.0f - pos, drawnCurve_);
        const float gb = base::crossfadeGain(pos, drawnCurve_);
        char da[16], dbB[16]; // lint-ok: text buffers
        // A and B: buttons (a tap jumps there), framed in their colour while the fader is at that end.
        const auto sideButton = [&](const RectF& b, std::string_view letter, float gain, std::uint32_t ink, bool full,
                                    char* buf, std::size_t n) {
            dl.fill(b, full ? theme::withOpacity(ink, 0.15f) : p.surface2, tk::radiusM);
            dl.stroke(b, full ? ink : p.borderStrong, full ? 2.0f : 1.0f, tk::radiusM);
            dl.text(b.x + b.w / 2, b.y + 52, Align::Centre, TextStyleId::Display, gain > 0.0f ? ink : p.text3, letter);
            dl.text(b.x + b.w / 2, b.y + b.h - 22, Align::Centre, TextStyleId::Label, p.text1, db(gain, buf, n));
        };
        sideButton(kButtonA, "A", ga, p.accent, pos <= 0.0f, da, sizeof da);
        sideButton(kButtonB, "B", gb, p.warn, pos >= 1.0f, dbB, sizeof dbB);
        const float hx = kGrooveX0 + (kGrooveX1 - kGrooveX0) * pos;
        dl.fill({kGrooveX0, kGrooveY - 3, hx - kGrooveX0, 6}, theme::withOpacity(p.accent, 0.7f), 3);
        dl.fill({hx, kGrooveY - 3, kGrooveX1 - hx, 6}, theme::withOpacity(p.warn, 0.7f), 3);
        constexpr int kTicks = 16; // lint-ok: the groove's ticks, every 1/16
        for (int i = 0; i <= kTicks; ++i)
        {
            const float tx = kGrooveX0 + (kGrooveX1 - kGrooveX0) * static_cast<float>(i) / kTicks;
            const bool major = i == 0 || i == kTicks / 2 || i == kTicks;
            draw::vline(dl, tx, kGrooveY + 18, kGrooveY + (major ? 38.0f : 26.0f), major ? p.borderStrong : p.border);
        }
        dl.text((kGrooveX0 + kGrooveX1) / 2, kGrooveY + 84, Align::Centre, TextStyleId::Caption, p.text3,
                "CENTER");
        if (v != nullptr && v->autoRunning)
            dl.text(v->autoTarget >= 0.5f ? kGrooveX1 - 70 : kGrooveX0 + 70, kGrooveY - 32, Align::Centre, TextStyleId::Caption,
                    v->autoTarget >= 0.5f ? p.warn : p.accent,
                    v->autoTarget >= 0.5f ? "AUTO \xE2\x86\x92\xE2\x86\x92\xE2\x86\x92"
                                          : "\xE2\x86\x90\xE2\x86\x90\xE2\x86\x90 AUTO");
        const RectF handle{hx - kHandleW / 2, kGrooveY - kHandleH / 2, kHandleW, kHandleH};
        dl.fill(handle, p.surface3, tk::radiusS);
        dl.stroke(handle, dragging_ ? p.accent : p.text1, 2, tk::radiusS);
        dl.fill({hx - 1.5f, handle.y + 12, 3, handle.h - 24}, p.text1, 1.5f);
        char value[8];
        std::snprintf(value, sizeof value, "%ld", std::lround(pos * 100.0f));
        dl.text(hx, kGrooveY - 68, Align::Centre, TextStyleId::Label, p.text1, value);
        if (! enabled) // OFF: the fader veiled, every track plays as without XFADER
        {
            const RectF veil{24, 466, 1232, kFader.y + kFader.h - 474};
            dl.fill(veil, theme::withOpacity(p.surface1, 0.9f), tk::radiusM);
            dl.text(640, kGrooveY, Align::Centre, TextStyleId::Title, p.text1, "XFADER OFF");
            dl.text(640, kGrooveY + 32, Align::Centre, TextStyleId::Caption, p.text2,
                    "ALL DECKS BYPASS THE FADER \xC2\xB7 TAP XFADER OFF TO ENABLE");
        }
    }

    ScreenHost* host_;
    bool dragging_ = false;
    mutable int drawnCurve_ = -1;
    mutable float drawnPos_ = -1.0f, drawnProgress_ = -1.0f;
    mutable std::uint16_t drawnGroups_ = 0;
    mutable bool drawnAuto_ = false;
    mutable int drawnPattern_ = -1;
    mutable bool drawnEnabled_ = true, drawnStrip_ = false;
};

std::unique_ptr<Widget> makeXfaderPanel(const ScreenSpec&, const BodyArgs& a)
{
    return std::make_unique<XfaderPanel>(a);
}
} // namespace

void registerXfader(ScreenRegistry& screens, BodyRegistry& bodies)
{
    bodies.add("XfaderPanel", &makeXfaderPanel);
    screens.add(ScreenSpec{.id = "xfader",
                           .title = "XFADER",
                           .parent = "mixer",
                           .body = BodyTemplate::Full,
                           .contextBar = ContextBarKind::Menu,
                           .rail = {},
                           .bodyComponent = "XfaderPanel",
                           .strip = {"XFADER",
                                     {"xf.pos", "xf.hpA", "xf.hpB", "xf.resA", "xf.resB", "xf.autoLen"},
                                     static_cast<std::uint8_t>(1u << 3)},
                           .meter = {}});
}
} // namespace gui::screens
