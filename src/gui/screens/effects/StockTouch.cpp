#include "gui/screens/effects/StockTouch.h"

#include "gui/screens/effects/visuals/VisualDraw.h"
#include "gui/theme/Glyphs.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/LiveMarks.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>
#include <cmath>

namespace gui::screens
{
void StockTouch::bind(const FxSlotView& slot, RectF plot)
{
    *this = {};
    plot_ = plot;
    const auto id = slot.effect;
    // Graphs take the highlighted pair. The EQ and filter have their own handles, so put complementary
    // faders below them. With no response plot each pair has a permanent pad of its own.
    if (id == "eq2")
        pairs_ = {Pair{0}, Pair{3}};
    else if (id == "filter")
        pairs_ = {Pair{1}, Pair{3}, Pair{5}};
    else if (id == "lofi")
        pairs_ = {Pair{1, 2}, Pair{3, 4}, Pair{0, 5}};
    else if (id == "distortion")
        pairs_ = {Pair{0, 4}, Pair{1, 2}, Pair{3, 5}};
    else if (id == "compressor")
        pairs_ = {Pair{3, 0}, Pair{1, 2}, Pair{4, 5}};
    else if (id == "ducker")
        pairs_ = {Pair{2, 5}, Pair{0, 1}, Pair{3}};
    else if (id == "reverb")
        pairs_ = {Pair{2, 3}, Pair{0, 1}, Pair{4, 5}};
    else if (id == "delay")
        pairs_ = {Pair{0, 1}, Pair{2, 5}};
    else if (id == "chorus")
        pairs_ = {Pair{0, 1}, Pair{3, 2}, Pair{5}};
    else // FLANGER, PHASER, bus DELAY
        pairs_ = {Pair{0, 1}, Pair{2, 3}, Pair{4, 5}};
    pads_ = id == "lofi" || id == "distortion";
    for (const auto pair : pairs_)
        if (pair.x >= 0)
            ++count_;
}

RectF StockTouch::tab(int i) const
{
    const float pitch = (plot_.w + 12) / static_cast<float>(count_);
    return {plot_.x + pitch * static_cast<float>(i), plot_.bottom() + 10, pitch - 12, 78};
}

RectF StockTouch::field(int i) const
{
    const auto r = tab(i);
    return pads_ ? RectF{r.x, plot_.y, r.w, plot_.h} : plot_;
}

bool StockTouch::owns(std::string_view key) const
{
    return active() && ! key.empty() && (key == drag_.key[0].view() || key == drag_.key[1].view());
}

// EffectPanel ends the stroke on every slot rebind (including track, scene, SYNC, effect and bypass).
bool StockTouch::current(ScreenHost& host) const
{
    const auto& state = host.state();
    return ! host.popupOpen() && state.popupSerial == drag_.popup && state.pattern == drag_.pattern &&
           state.shift == drag_.shift && state.heldPatternSteps() == drag_.steps;
}

bool StockTouch::down(ScreenHost& host, const FxSlotView& slot, bool shifted, float x, float y)
{
    end();
    const auto& state = host.state();
    for (int i = 0; i < count_; ++i)
    {
        const auto [a, b] = pairs_[i];
        const auto r = tab(i);
        const bool onTab = contains(r, x, y);
        if (! onTab && (b < 0 || (! pads_ && selected_ != i) || ! contains(field(i), x, y)))
            continue;
        const auto& columns = shifted ? slot.shiftColumns : slot.columns;
        const auto first = columns[a];
        const auto second = b < 0 ? std::string_view{} : columns[b];
        if (first.empty() || (b >= 0 && second.empty()))
            return false;
        const auto scope = state.trackScope();
        if (onTab && (b >= 0 || state.shift))
        {
            // Tap either axis to choose this pair. Drag its name vertically to turn just that encoder.
            // SHIFT keeps the strip's tap-to-reset and fine adjustment on a single fader too.
            if (b >= 0)
                selected_ = i;
            host.dragColumn(b < 0 || x < r.x + r.w / 2 ? a : b);
            return true;
        }
        if (host.mapParameter(first, scope))
            return true;
        Stroke stroke;
        stroke.key[0].set(first);
        stroke.key[1].set(second);
        for (int axis = 0; axis < (b < 0 ? 1 : 2); ++axis)
        {
            const auto key = stroke.key[axis].view();
            const auto* spec = host.values().spec(key);
            if (! spec || (state.stepHeld && ! spec->lockable))
                return true;
            float v = host.values().get(key, scope);
            if (state.stepHeld)
                host.values().lockOf(key, scope, state.heldPatternStep(), v);
            stroke.start[axis] = v;
        }
        stroke.group = i;
        stroke.shift = state.shift;
        stroke.popup = state.popupSerial;
        stroke.pattern = state.pattern;
        stroke.steps = state.heldPatternSteps();
        stroke.x = x;
        stroke.y = y;
        stroke.width = onTab ? r.w - 40 : std::min(680.0f, field(i).w - 40);
        stroke.gesture = ParamSource::nextGesture();
        drag_ = stroke;
        return true;
    }
    return false;
}

bool StockTouch::move(ScreenHost& host, float x, float y)
{
    if (! current(host))
    {
        end();
        return false;
    }
    auto& state = host.state();
    auto& values = host.values();
    const auto scope = state.trackScope();
    // Relative pickup, with a small dead zone per axis. A tap never changes a sound, and an orthogonal
    // sweep leaves the untouched value (even an off-grid preset) exactly as it was.
    const auto travel = [](float delta) { return std::copysign(std::max(0.0f, std::abs(delta) - 8), delta); };
    const float delta[] = {travel(x - drag_.x) / drag_.width, travel(drag_.y - y) / 208};
    std::array<ParamSource::ParamEdit, 2> params{};
    std::array<ParamSource::LockEdit, 2 * base::kStepsPerPattern> locks{};
    std::size_t n = 0;
    for (int axis = 0; axis < 2; ++axis)
    {
        const auto key = drag_.key[axis].view();
        if (key.empty())
            continue;
        const auto* spec = values.spec(key);
        if (! spec)
            continue;
        const float start = drag_.start[axis];
        const float next = spec->clamp(start + delta[axis] * (spec->maxValue - spec->minValue));
        const float target =
            delta[axis] == 0 || spec->fineStep <= 0
                ? next
                : spec->clamp(spec->minValue + std::round((next - spec->minValue) / spec->fineStep) * spec->fineStep);
        if (target == start && ! drag_.moved[axis])
            continue;
        if (state.stepHeld)
        {
            if (! spec->lockable)
                continue;
            for (int step = 0; step < base::kStepsPerPattern; ++step)
                if (drag_.steps[step])
                {
                    float old = 0;
                    if (! values.lockOf(key, scope, step + 1, old) || old != target)
                        locks[n++] = {key, step + 1, target};
                }
        }
        else if (values.get(key, scope) != target)
            params[n++] = {key, target};
        drag_.moved[axis] |= target != start;
    }
    if (n && state.stepHeld)
    {
        values.setLocks(scope, {locks.data(), n}, drag_.gesture);
        state.markStepKeysEdited();
    }
    else if (n)
        values.setParams(scope, {params.data(), n}, drag_.gesture);
    return true;
}

namespace
{
void direction(DrawList& dl, float x, float y, bool vertical, std::uint32_t colour)
{
    const auto line = [&](float a, float b, float c, float d)
    {
        if (vertical)
            glyph::line(dl, x + b, y + a, x + d, y + c, 2.5f, colour);
        else
            glyph::line(dl, x + a, y + b, x + c, y + d, 2.5f, colour);
    };
    line(-11, 0, 11, 0);
    for (const float side : {-1.0f, 1.0f})
    {
        line(11 * side, 0, 5 * side, -6);
        line(11 * side, 0, 5 * side, 6);
    }
}

void ribbon(DrawList& dl, const UiContext& ctx, RectF r, const StockTouch::Axis& axis, bool vertical, bool fader,
            bool hot, std::uint32_t ink)
{
    const auto& p = ctx.palette;
    const auto& s = *axis.spec;
    const float x = r.x + 18, w = r.w - 36, y = r.y + 55;
    const float t = s.normalised(axis.value);
    const auto colour = axis.locked ? p.mod : ink;
    char value[48], fitted[48];
    s.formatValue(axis.value, value, sizeof value);
    const float mid = r.y + 27;
    const auto label = hot && ! fader ? std::string_view{value} : axis.label;
    const float room = fader ? w * 0.54f : w - 36;
    const auto style =
        fitStyle(ctx.measure, {TextStyleId::BodyStrong, TextStyleId::Label, TextStyleId::Caption}, label, room);
    if (! fader)
        direction(dl, x + 12, mid, vertical, colour);
    dl.text(fader ? x : x + 34, CapMid{mid}, Align::Left, style, p.text1,
            TrackTile::middleTruncate(label, room, style, ctx.measure, fitted, sizeof fitted));
    if (fader)
    {
        const auto size = fitStyle(ctx.measure, {TextStyleId::BodyStrong, TextStyleId::Label}, value, w * 0.44f);
        dl.text(x + w, CapMid{mid}, Align::Right, size, p.text2,
                TrackTile::middleTruncate(value, w * 0.44f, size, ctx.measure, fitted, sizeof fitted));
    }

    // FILTER gain is asymmetric (-30 to +15 dB). Its zero is at the default, as are both DUCKER curves.
    const float from = s.bipolar ? s.normalised(s.defaultValue.value_or(0.5f)) : 0;
    dl.fill({x, y - 3, w, 6}, p.borderStrong, 3);
    if (t != from)
        dl.fill({x + w * std::min(t, from), y - 3, w * std::abs(t - from), 6}, colour, 3);
    if (s.bipolar)
        dl.fill({x + w * from - 1, y - 7, 2, 14}, p.text2);
    dl.fill({x + w * t - 4, y - 9, 8, 18}, p.text1, 2);
    live::trackMark(dl, p, x, w, y - 1, t, axis.heard);
}

void pad(DrawList& dl, const tokens::Palette& p, RectF r, float u, float v, std::uint32_t ink, bool hot)
{
    fxvis::zoneBox(dl, p, r);
    const float x0 = r.x + 20, y0 = r.y + 16, w = r.w - 40, h = r.h - 32;
    for (int i = 0; i <= 8; ++i)
    {
        const float x = x0 + w * static_cast<float>(i) / 8;
        fxvis::vline(dl, x, y0, y0 + h, i == 4 ? p.borderStrong : p.border);
        for (int j = 0; j <= 4; ++j)
            dl.fill({x - 2, y0 + h * static_cast<float>(j) / 4 - 2, 4, 4}, p.borderStrong, 1);
    }
    for (int i = 0; i <= 4; ++i)
        fxvis::hline(dl, x0, x0 + w, y0 + h * static_cast<float>(i) / 4, i == 2 ? p.borderStrong : p.border);
    const float x = x0 + u * w, y = y0 + (1 - v) * h;
    dl.fill({x0, y, u * w, v * h}, theme::withOpacity(ink, hot ? 0.25f : 0.12f));
    fxvis::hline(dl, x0, x0 + w, y, ink, 2);
    fxvis::vline(dl, x, y0, y0 + h, ink, 2);
    dl.fill({x - 13, y - 13, 26, 26}, p.bg, 6);
    dl.stroke({x - 11, y - 11, 22, 22}, ink, 3, 4);
    dl.fill({x - 4, y - 4, 8, 8}, p.text1, 2);
}
} // namespace

void StockTouch::hint(DrawList& dl, const UiContext& ctx, float right, float mid, std::uint32_t ink) const
{
    const auto text = pads_ ? "DRAG PADS" : pairs_[0].y < 0 ? "DRAG POINTS" : "DRAG GRAPH";
    const auto style = TextStyleId::Label;
    const float cx = right - (ctx.measure ? ctx.measure(style, text) : 128) - 26;
    direction(dl, cx, mid, false, ink);
    direction(dl, cx, mid, true, ink);
    dl.text(right, CapMid{mid}, Align::Right, style, ctx.palette.text2, text);
}

void StockTouch::draw(DrawList& dl, const UiContext& ctx, const Axes& axes, std::uint32_t ink) const
{
    const auto& p = ctx.palette;
    for (int i = 0; i < count_; ++i)
    {
        const auto [a, b] = pairs_[i];
        if (! axes[a].spec || (b >= 0 && ! axes[b].spec))
            continue;
        const auto r = tab(i);
        const bool hot = drag_.group == i;
        const bool selected = b >= 0 && ! pads_ && selected_ == i;
        const auto colour = hot || selected || pads_ || b < 0 ? ink : p.text3;
        dl.fill(r, p.surface2, tokens::radiusS);
        if (hot || selected)
        {
            dl.fill(r, theme::withOpacity(ink, hot ? 0.24f : 0.12f), tokens::radiusS);
            dl.stroke(r, ink, 2, tokens::radiusS);
            if (selected)
                dl.fill({r.x + r.w / 2 - 24, r.y - 5, 48, 8}, ink, 4);
        }
        if (b < 0)
        {
            ribbon(dl, ctx, r, axes[a], false, true, hot, ink);
            continue;
        }
        if (pads_)
            pad(dl, p, field(i), axes[a].heard, axes[b].heard, ink, hot);
        const float half = r.w / 2;
        ribbon(dl, ctx, {r.x, r.y, half, r.h}, axes[a], false, false, hot, colour);
        ribbon(dl, ctx, {r.x + half, r.y, half, r.h}, axes[b], true, false, hot, colour);
        fxvis::vline(dl, r.x + half, r.y + 14, r.bottom() - 14, p.borderStrong);
    }
}
} // namespace gui::screens
