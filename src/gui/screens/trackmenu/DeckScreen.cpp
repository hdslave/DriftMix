// DECK: the full page of a DECK track. The song runs through a playhead that stands still, with its beats, CUE and hot
// cues in it, over the whole song; below them its time, tempo, key and place in the bar, the deck's keys, loops, its sixteen hot
// cues and its own XY pad.
//
// A finger that moves on the song or stays on it scratches here, or nudges it (JOG); a tap leaves the song alone. One on
// the whole song jumps. CUE plays as long as it is held. A tap on a hot cue sets it or jumps to it, SHIFT and a tap takes
// it off, as the pads do in SLICE. STRIP hands the touch strip to this deck: SEARCH moves through the song, SCRATCH or
// NUDGE does what a finger on the song does. The rotary goes from key to key and presses them; the knobs are the deck's
// (DeckKnobs.h), the pad's own while its name is selected.
#include "gui/core/Owners.h"
#include "gui/core/ScreenHost.h"
#include "gui/core/ScreenSpec.h"
#include "gui/core/Touch.h"
#include "gui/core/UiState.h"
#include "gui/screens/Screens.h"
#include "gui/screens/TrackInfo.h"
#include "gui/screens/mixer/MasterMeterParts.h"
#include "gui/screens/trackmenu/DeckDisplay.h"
#include "gui/screens/trackmenu/DeckKnobs.h"
#include "gui/screens/trackmenu/DeckPadCard.h"
#include "gui/screens/trackmenu/DeckView.h"
#include "gui/screens/trackmenu/DeckWave.h"
#include "gui/theme/Draw.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/DeckTransport.h"
#include "gui/widgets/ModuleCard.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string_view>

namespace gui::screens
{
namespace
{
namespace tk = ::gui::tokens;
using Kind = hal::ControlEvent::Kind;

constexpr RectF kBody {16, 152, 1248, 480};
constexpr RectF kHead {16, 152, 1248, 56};
constexpr RectF kBank {798, 152, 150, 56};
constexpr RectF kJumpBack {956, 152, 150, 56}, kJumpAhead {1114, 152, 150, 56};
constexpr float kWaveX = 35.2f, kWaveY = 216;
constexpr int kWaveW = 756, kWaveRows = 85;
constexpr RectF kPad {978, 412, 286, 220};
constexpr float kLeft = 16, kRight = 966; // of what is beside the pad

constexpr RectF kInfo {kLeft, 412, kRight - kLeft, 48};
static_assert(kBank.y + kBank.h < kWaveY - 4);
static_assert(kWaveY + DeckWave::height(kWaveRows) + 4 <= kInfo.y);
constexpr RectF kBeatOne {kInfo.x + 364, kInfo.y, 146, kInfo.h};
constexpr float kKeysY = 462, kKeysH = 64, kKeyGap = 8;
constexpr float kCuesY = 530, kCueH = 49, kCueGap = 4;
constexpr int kCuesAcross = base::kPads / 2;

enum Key : int
{
    kCueKey,
    kPlayKey,
    kRestartKey,
    kSyncItem,
    kQuantizeItem,
    kJogItem,
    kStripItem,
    kKeys
};
constexpr std::string_view kLabels[kKeys] = {"CUE", "PLAY", "RESTART", "SYNC", "QUANTIZE", "JOG", "STRIP"};
constexpr int kHotCue0 = kKeys, kPadItem = kHotCue0 + base::kPads, kBack = kPadItem + 1,
              kAhead = kBack + 1, kBankItem = kAhead + 1, kItems = kBankItem + 1;

using Loop = base::LoopAction;
constexpr std::array kActions {Loop::In, Loop::Out, Loop::Half, Loop::Double, Loop::Reloop, Loop::Slip};
constexpr std::array kEighths {8, 16, 32, 64, 128, 256};
constexpr int kAcross = static_cast<int>(kActions.size());
constexpr RectF loopRect(int i) noexcept
{
    constexpr float w = (kRight - kLeft - (kAcross - 1) * kCueGap) / kAcross;
    return {kLeft + static_cast<float>(i % kAcross) * (w + kCueGap),
            kCuesY + static_cast<float>(i / kAcross) * (kCueH + kCueGap), w, kCueH};
}

bool available(int i, const DeckView* v)
{
    if (v == nullptr || ! v->ready() || i < 0 || i >= 2 * kAcross)
        return false;
    if (i >= kAcross)
        return v->beat > 0;
    switch (kActions[static_cast<std::size_t>(i)])
    {
        case Loop::Out: return v->loop.pending();
        case Loop::Half:
        case Loop::Double: return v->loop.active;
        case Loop::Reloop: return v->loop.out > v->loop.in;
        default: return true;
    }
}

constexpr RectF keyRect(int i) noexcept
{
    constexpr float widths[kKeys] = {126, 192, 122, 103, 132, 107, 120};
    float x = kLeft;
    for (int n = 0; n < i; ++n)
        x += widths[n] + kKeyGap;
    return {x, kKeysY, widths[i], kKeysH};
}
static_assert(keyRect(kStripItem).x + keyRect(kStripItem).w == kRight);
constexpr RectF hotCueRect(int i) noexcept
{
    constexpr float w = (kRight - kLeft - (kCuesAcross - 1) * kCueGap) / kCuesAcross;
    return {kLeft + static_cast<float>(i % kCuesAcross) * (w + kCueGap),
            kCuesY + static_cast<float>(i / kCuesAcross) * (kCueH + kCueGap), w, kCueH};
}
static_assert(hotCueRect(base::kPads - 1).y + kCueH <= kBody.y + kBody.h);

class DeckPanel final : public Widget, public StripOwner, public HoldOwner, public LeaveGuard
{
public:
    explicit DeckPanel(const BodyArgs& a) noexcept
        : host_(a.host), knobs_(a.host), wave_(a.host, kWaveX, kWaveY, kWaveW, kWaveRows), pad_(a.host, kPad)
    {
    }
    RectF bounds() const noexcept override { return kBody; }

    // ---- the strip ----

    const StripSpec* contextualStrip() const override
    {
        return focus_ == kPadItem ? &DeckPadCard::kStrip : &DeckKnobs::kStrip;
    }
    const ColumnSpec* stripSpec(std::string_view key) const override
    {
        return focus_ == kPadItem ? nullptr : DeckKnobs::spec(key);
    }
    void stripColumn(int column0, ParamColumnModel& c) const override
    {
        focus_ == kPadItem ? pad_.column(column0, c) : knobs_.column(column0, c);
    }
    bool stripTurn(int column0, const ColumnSpec&, int detents, bool fine) override
    {
        return focus_ != kPadItem && knobs_.turn(column0, detents, fine);
    }
    bool stripReset(int, std::string_view key) override { return focus_ != kPadItem && knobs_.reset(key); }

    // ---- what is pressed ----

    bool handle(const hal::ControlEvent& e, UiContext& ctx) override
    {
        if (host_ == nullptr)
            return false;
        if (e.control == hal::Control::Selector && e.kind == Kind::Turn)
        {
            turn(e.value);
            return true;
        }
        if (e.control == hal::Control::SelectorPush && e.kind == Kind::Press)
        {
            press(focus_);
            return true;
        }
        if (e.control == hal::Control::SelectorPush && e.kind == Kind::Release && (cueHeld_ || hotHeld_))
        {
            endCue();
            return true;
        }
        if (! touch::isTouch(e))
            return false;
        const float x = touch::x(e), y = touch::y(e);
        const double ms = e.timeNs > 0 ? static_cast<double>(e.timeNs) / 1e6 : ctx.nowMs;
        const auto* v = view();
        if (e.value == touch::kDown)
            return down(v, x, y, ctx.nowMs, ms);
        const bool lifted = e.value == touch::kUp;
        if (cueHeld_ || hotHeld_)
        {
            if (lifted)
                endCue();
            return true;
        }
        if (lifted ? pad_.lift(ms) : pad_.drag(x, y, ctx.nowMs, ms))
            return true;
        if (wave_.grip() == DeckWave::Grip::None)
            return false;
        if (lifted)
            wave_.lift();
        else if (v != nullptr)
            wave_.drag(*v, x, y, ctx.nowMs);
        return true;
    }
    void releaseHold() override { drop(); }
    bool holdsTrack() const override { return true; }
    bool mayLeave(std::string_view) override
    {
        drop();
        return true;
    }

    // ---- the picture ----

    bool dirty(double nowMs) const override
    {
        const auto* v = view();
        return shownOf(v) != shown_ || (v != nullptr && v->ready() && wave_.dirty(*v, nowMs)) || pad_.dirty(v, nowMs);
    }

    void build(DrawList& dl, const UiContext& ctx) const override
    {
        if (host_ == nullptr)
            return;
        const auto* v = view();
        wave_.tick(v, ctx.nowMs);
        shown_ = shownOf(v);
        const auto colour = trackColour();
        head(dl, ctx, v);
        const RectF song {kBody.x, kWaveY - 4, kBody.w, DeckWave::height(kWaveRows) + 8};
        if (v == nullptr || v->state == DeckView::State::Empty)
            ModuleCard::emptyPlace(dl, ctx, song, tk::radiusM);
        else
            draw::controlFace(dl, ctx.palette, song, draw::plotPanelInk(ctx.palette), tk::radiusS);
        if (v != nullptr && v->ready())
            wave_.draw(dl, ctx, *v, colour);
        else
            DeckDisplay::nothing(dl, ctx, isDeck() ? v : nullptr, song);
        info(dl, ctx, v);
        keys(dl, ctx, v);
        if (cues_)
            hotCues(dl, ctx, v);
        else
            loops(dl, ctx, v);
        pad_.draw(dl, ctx, v, focus_ == kPadItem);
    }

private:
    // What of the view the texts and keys show: another one draws the frame again.
    struct Shown
    {
        int track = 0, strip = 0, key = 0, beatOfBar = -1;
        std::string_view doing {};
        DeckView::State state = DeckView::State::Empty;
        bool broken = false, searching = false, sync = false, quantize = false, nudge = false, playing = false, cueing = false;
        std::int64_t tenths = 0, length = 0, bpm = 0, speed = 0;
        std::array<double, base::kPads> hotCues {};
        base::DeckLoop<double> loop;
        bool cues = false, markedBar = false, shift = false;
        friend bool operator== (const Shown&, const Shown&) = default;
    };

    const DeckView* view() const { return host_ != nullptr ? host_->viewAs<DeckView>(kDeckView) : nullptr; }
    // Another track may be selected here, of any type.
    bool isDeck() const { return trackMode(*host_, host_->state().selectedTrack) == 5; } // TrackInfo: DECK
    bool browse() { return host_->open(isDeck() ? "track.browse" : "track.menu"); }
    std::uint32_t trackColour() const { return padInk(*host_, host_->state().selectedTrack); }
    // 0 … 3, the beat of the bar the song is in; below 0 not known.
    int beatOfBar(const DeckView& v) const noexcept
    {
        return v.beatOfBar(wave_.seconds(v));
    }
    Shown shownOf(const DeckView* v) const noexcept
    {
        if (v == nullptr)
            return {};
        const auto hundredths = [](double x) { return static_cast<std::int64_t>(std::llround(x * 100.0)); };
        Shown s;
        s.track = v->track, s.strip = v->strip, s.key = v->key;
        s.beatOfBar = beatOfBar(*v);
        s.doing = DeckDisplay::doing(*v);
        s.state = v->state;
        s.broken = ! v->error.empty(), s.searching = v->searching;
        s.sync = v->sync, s.quantize = v->quantize, s.nudge = v->nudge, s.playing = v->playing, s.cueing = v->cueing;
        s.tenths = static_cast<std::int64_t>(std::floor((wave_.seconds(*v) + 1e-6) * 10.0));
        s.length = static_cast<std::int64_t>(std::floor((v->length + 1e-6) * 10.0));
        s.bpm = hundredths(v->bpm());
        s.speed = hundredths((v->speed - 1.0) * 100.0);
        s.hotCues = v->hotCues;
        s.loop = v->loop;
        s.cues = cues_;
        s.markedBar = v->markedBar;
        s.shift = host_->state().shift;
        return s;
    }

    // ---- pressing ----

    bool usable(int i) const
    {
        const auto* v = view();
        if (i == kBack || i == kAhead)
            return v != nullptr && v->ready() && v->beat > 0;
        if (! cues_ && i >= kHotCue0 && i < kPadItem)
            return available(i - kHotCue0, v);
        return i >= 0 && i < kItems;
    }
    void turn(int detents)
    {
        const int step = detents < 0 ? -1 : 1;
        for (int n = std::abs(detents); n > 0; --n)
        {
            int next = focus_ + step;
            while (next >= 0 && next < kItems && ! usable(next))
                next += step;
            if (next < 0 || next >= kItems)
                return;
            focus_ = next;
        }
    }
    void press(int i)
    {
        const auto* v = view();
        if (v == nullptr || ! usable(i))
            return;
        const auto track = host_->state().trackScope();
        if (i == kBankItem)
            cues_ = ! cues_;
        else if (i == kPadItem)
            host_->open(kDeckXyScreen);
        else if (i == kBack || i == kAhead)
            host_->command({kDeckJump, (i == kBack ? -1 : 1) * (host_->state().shift ? 16 : 4)});
        else if (i == kStripItem) // OFF, SEARCH, JOG's, OFF …
            host_->values().set(kDeckStripKey, track, static_cast<float>((v->strip + 1) % 3));
        else if (i == kQuantizeItem)
            host_->values().set(kDeckQuantizeKey, track, v->quantize ? 0.0f : 1.0f);
        else if (i == kJogItem)
            host_->values().set(kDeckNudgeKey, track, v->nudge ? 0.0f : 1.0f);
        else if (v->state == DeckView::State::Empty)
            browse();
        else if (i >= kHotCue0 && ! cues_)
        {
            const auto j = static_cast<std::size_t>(i - kHotCue0);
            const bool beat = j >= kActions.size();
            const auto action = beat ? Loop::Auto : kActions[j];
            host_->command({kDeckLoop, static_cast<int>(action), beat ? kEighths[j - kActions.size()] : 0});
        }
        else if (i >= kHotCue0)
        {
            if (v->loop.slip && ! host_->state().shift)
                hotHeld_ = host_->command({kDeckHotHold, 1, i - kHotCue0});
            else
                host_->command({kDeckHotCue, i - kHotCue0, host_->state().shift ? 1 : 0});
        }
        else if (i == kCueKey)
            cueHeld_ = host_->command({kDeckCue, 1});
        else if (i == kPlayKey)
            host_->command({kDeckPlay});
        else if (i == kRestartKey)
            host_->command({kDeckRestart});
        else if (i == kSyncItem)
            host_->command({kDeckSyncKey, v->sync ? 0 : 1});
    }
    bool down(const DeckView* v, float x, float y, double nowMs, double ms)
    {
        drop(); // a finger is down once at a time
        const auto hit = pad_.press(x, y, nowMs, ms);
        if (hit != DeckPadCard::Hit::Nothing)
        {
            const bool again = hit == DeckPadCard::Hit::Name && focus_ == kPadItem;
            focus_ = kPadItem;
            if (again)
                press(kPadItem);
            return true;
        }
        if (v == nullptr)
            return false;
        if (v->ready() && contains(kBeatOne, x, y))
        {
            if (host_->state().shift ? v->markedBar : (v->beat > 0 && ! v->waiting))
                host_->command({kDeckBeatOne, host_->state().shift ? 1 : 0});
            return true;
        }
        if (v->ready() && contains(wave_.wholeHit(), x, y))
            wave_.press(*v, x, y, DeckWave::Grip::Aim, nowMs);
        else if (v->ready() && contains(wave_.nearArea(), x, y))
            wave_.press(*v, x, y, DeckWave::Grip::Touch, nowMs);
        else if (y >= kWaveY && y < kInfo.y - 8 && v->state == DeckView::State::Empty)
            return browse();
        else if (const int i = itemAt(x, y); i >= 0)
        {
            focus_ = i;
            press(i);
        }
        else
            return false;
        return true;
    }
    int itemAt(float x, float y) const
    {
        const auto grown = [](RectF r, float by) { return RectF {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by}; };
        for (int i = 0; i < kKeys; ++i)
            if (contains(grown(keyRect(i), 3), x, y))
                return i;
        if (contains(kBank, x, y))
            return kBankItem;
        for (int i = 0; i < (cues_ ? base::kPads : 2 * kAcross); ++i)
            if (contains(grown(cues_ ? hotCueRect(i) : loopRect(i), kCueGap / 2), x, y))
                return kHotCue0 + i;
        if (contains(kJumpBack, x, y) && usable(kBack))
            return kBack;
        return contains(kJumpAhead, x, y) && usable(kAhead) ? kAhead : -1;
    }
    void endCue()
    {
        if (hotHeld_)
            host_->command({kDeckHotHold, 0});
        if (cueHeld_)
            host_->command({kDeckCue, 0});
        cueHeld_ = hotHeld_ = false;
    }
    void drop() // the finger is gone, or goes on elsewhere
    {
        wave_.drop();
        pad_.drop();
        if (cueHeld_ || hotHeld_)
            endCue();
    }

    // ---- drawing ----

    void chip(DrawList& dl, const tk::Palette& p, RectF r, int track) const
    {
        dl.fill(r, padInk(*host_, track), tk::radiusXs);
        FixedText<4> n; // lint-ok: text size
        n.format(p.noir ? "%02d" : "%d", track);
        dl.text(r.x + r.w / 2, CapMid {r.y + r.h / 2}, Align::Centre, TextStyleId::Label, theme::trackLabelInk(p), n.view());
    }
    void head(DrawList& dl, const UiContext& ctx, const DeckView* v) const
    {
        const auto& p = ctx.palette;
        const float mid = kHead.y + kHead.h / 2;
        chip(dl, p, {kHead.x, mid - 14, 36, 28}, host_->state().selectedTrack);
        const bool cover = v && v->song && v->song->cover.pixels;
        if (cover)
            dl.image({kHead.x + 48, mid - 28, 56, 56}, v->song->cover);
        const float x = kHead.x + (cover ? 116 : 52);
        FixedText<32> loop;
        if (v != nullptr && v->ready())
        {
            const auto& m = v->loop;
            if (m.error == base::LoopError::Short)
                loop.set("TOO SHORT");
            else if (m.error == base::LoopError::Long)
                loop.set("LOOP LIMIT");
            else if (m.error == base::LoopError::End)
                loop.set("SONG END");
            else if (m.pending())
                loop.set("SET OUT");
            else if (m.active && v->beat > 0)
                loop.format("%s %.3g", m.slip ? "SLIP" : "LOOP", (m.out - m.in) / v->beat);
            else if (m.active)
                loop.format("%s %.2fs", m.slip ? "SLIP" : "LOOP", m.out - m.in);
            else if (m.slip)
                loop.set("SLIP");
        }
        const float right = kBank.x - (loop.view().empty() ? 168 : 320);
        if (! loop.view().empty())
            dl.text(kBank.x - 16, CapMid {mid}, Align::Right, TextStyleId::Label, p.warn, loop.view());
        const bool song = v != nullptr && ! v->name.empty();
        const auto* tags = v && v->song ? &v->song->info : nullptr;
        const bool artist = tags && ! tags->artist.empty();
        const auto title = tags && ! tags->title.empty() ? std::string_view(tags->title)
                                                         : song ? v->name : std::string_view("NO SONG");
        TrackTile::drawName(dl, ctx, x, mid - (artist ? 12 : 0), right - x, TextStyleId::Title,
                            song ? p.text1 : p.text3, title);
        if (artist)
            TrackTile::drawName(dl, ctx, x, mid + 15, right - x, TextStyleId::Caption, p.text2, tags->artist);
        if (v != nullptr && v->ready())
            dl.text(right + 148, CapMid {mid}, Align::Right, TextStyleId::Label, DeckDisplay::inkOf(*v, p),
                    ! v->error.empty() ? std::string_view("READ ERROR") : DeckDisplay::doing(*v));
        const bool wide = host_->state().shift;
        const bool off = v == nullptr || ! v->ready() || v->beat <= 0;
        Button::draw(dl, ctx, kBank, {cues_ ? "LOOPS" : "HOT CUES", ButtonStyle::Plain,
                                     false, false, focus_ == kBankItem});
        Button::draw(dl, ctx, kJumpBack, {wide ? "-16 BEATS" : "-4 BEATS", ButtonStyle::Plain, off, false, focus_ == kBack});
        Button::draw(dl, ctx, kJumpAhead, {wide ? "+16 BEATS" : "+4 BEATS", ButtonStyle::Plain, off, false, focus_ == kAhead});
    }
    void info(DrawList& dl, const UiContext& ctx, const DeckView* v) const
    {
        if (v == nullptr || ! v->ready())
            return;
        const auto& p = ctx.palette;
        const float mid = kInfo.y + kInfo.h / 2;
        const double seconds = wave_.seconds(*v);
        FixedText<16> gone, left; // lint-ok: text size
        DeckKnobs::time(seconds, gone);
        DeckKnobs::time(v->length - seconds, left);
        FixedText<24> minus, bpm, tempo, key;
        minus.format("-%.*s", static_cast<int>(left.view().size()), left.view().data());
        const bool aims = wave_.grip() == DeckWave::Grip::Aim;
        const bool hours = v->length >= 3600; // two more digits each
        dl.text(kInfo.x + 4, CapMid {mid}, Align::Left, hours ? TextStyleId::ValueL : TextStyleId::Display,
                aims ? p.accent : p.text1, gone.view());
        dl.text(kInfo.x + (hours ? 196.0f : 224.0f), CapMid {mid}, Align::Left, TextStyleId::Value, p.text2,
                minus.view());

        // The beat of the bar, one lamp each.
        const int beat = beatOfBar(*v);
        const bool reset = host_->state().shift;
        const bool enabled = reset ? v->markedBar : (beat >= 0 && ! v->waiting);
        dl.fill(kBeatOne, p.surface3, tk::radiusXs);
        dl.text(kBeatOne.x + kBeatOne.w / 2, CapMid {mid - 9}, Align::Centre, TextStyleId::Caption,
                ! enabled ? p.text3 : v->markedBar ? p.accent : p.text1, reset ? "RESET 1" : "SET 1");
        for (int i = 0; i < 4; ++i)
        {
            const RectF lamp {kInfo.x + 372 + 34.0f * static_cast<float>(i), mid + 5, 28, 12};
            if (i == beat)
                dl.fill(lamp, i == 0 ? p.accent : p.text1, tk::radiusXs);
            else
                dl.stroke(lamp, beat < 0 ? p.border : p.borderStrong, 1, tk::radiusXs);
        }
        const auto pair = [&](float right, std::string_view name, std::string_view value, std::uint32_t ink) {
            dl.text(right, CapMid {mid + 9}, Align::Right, TextStyleId::Value, ink, value);
            dl.text(right, CapMid {mid - 15}, Align::Right, TextStyleId::Caption, p.text2, name);
        };
        const double percent = (v->speed - 1.0) * 100.0;
        if (v->beat > 0)
            bpm.format("%.2f", v->bpm());
        else
            bpm.format("%s", v->searching ? "..." : "--");
        tempo.format(std::abs(percent) < 0.005 ? "%.2f%%" : "%+.2f%%", std::abs(percent) < 0.005 ? 0.0 : percent);
        key.format(v->key == 0 ? "%d" : "%+d", v->key);
        pair(kInfo.x + 658, "BPM", bpm.view(), v->beat > 0 ? p.text1 : p.text2);
        pair(kInfo.x + 814, "TEMPO", tempo.view(), p.text1);
        pair(kInfo.right() - 8, "KEY", key.view(), v->key != 0 ? p.accent : p.text1);
    }
    void keys(DrawList& dl, const UiContext& ctx, const DeckView* v) const
    {
        const std::string_view jog = v != nullptr && v->nudge ? "NUDGE" : "SCRATCH";
        const std::string_view strips[] = {"RIBBON", "SEARCH", jog};
        const bool ready = v != nullptr && v->ready();
        for (int i = 0; i < kKeys; ++i)
        {
            ButtonModel m {.label = kLabels[i], .disabled = ! ready, .focused = focus_ == i};
            bool lit = false;
            if (ready && i == kCueKey)
                lit = v->cueing;
            else if (i == kPlayKey)
            {
                deckTransport(dl, ctx, keyRect(i), ready, ready && v->playing && ! v->cueing, m.focused);
                continue;
            }
            else if (ready && i == kSyncItem)
                lit = v->sync;
            else if (i == kQuantizeItem && v != nullptr)
                lit = v->quantize, m.disabled = false;
            else if (i == kStripItem && v != nullptr)
                lit = v->strip != 0, m.disabled = false,
                m.line2 = strips[static_cast<std::size_t>(std::clamp(v->strip, 0, 2))];
            else if (i == kJogItem && v != nullptr)
                lit = v->nudge, m.disabled = false, m.line2 = jog;
            m.style = lit ? ButtonStyle::Primary : ButtonStyle::Plain;
            Button::draw(dl, ctx, keyRect(i), m);
        }
    }
    void loops(DrawList& dl, const UiContext& ctx, const DeckView* v) const
    {
        constexpr std::string_view labels[] = {"LOOP IN", "LOOP OUT", "HALVE", "DOUBLE", "RELOOP", "SLIP",
                                               "1 BEAT", "2 BEATS", "4 BEATS", "8 BEATS", "16 BEATS", "32 BEATS"};
        const auto m = v != nullptr ? v->loop : base::DeckLoop<double> {};
        for (int i = 0; i < 2 * kAcross; ++i)
        {
            bool lit = (i == 0 && m.pending()) || (i == 4 && m.active) || (i == 5 && m.slip);
            if (i >= kAcross && m.active && v->beat > 0)
                lit = std::abs((m.out - m.in) / v->beat - kEighths[static_cast<std::size_t>(i - kAcross)] / 8.0) < 0.01;
            const auto label = i == 4 && m.active ? "EXIT" : labels[i];
            Button::draw(dl, ctx, loopRect(i), {label, lit ? ButtonStyle::Primary : ButtonStyle::Plain,
                                                ! available(i, v), false, focus_ == kHotCue0 + i});
        }
    }
    // A set one has its number and place, on its pad's colour; an empty one is a place's outline.
    void hotCues(DrawList& dl, const UiContext& ctx, const DeckView* v) const
    {
        const auto& p = ctx.palette;
        for (int i = 0; i < base::kPads; ++i)
        {
            const auto r = hotCueRect(i);
            const double at = v != nullptr ? v->hotCues[static_cast<std::size_t>(i)] : DeckView::kNoCue;
            const bool set = at >= 0;
            const float mid = r.y + r.h / 2;
            FixedText<4> n; // lint-ok: text size
            n.format("%d", i + 1);
            if (set)
            {
                FixedText<16> time; // lint-ok: text size
                DeckKnobs::time(at, time);
                const auto ink = theme::trackLabelInk(p);
                dl.fill(r, theme::trackColour(p, DeckView::colourOf(i)), tk::radiusS);
                dl.text(r.x + 8, CapMid {mid}, Align::Left, TextStyleId::Label, ink, n.view());
                dl.text(r.right() - 8, CapMid {mid}, Align::Right, TextStyleId::Caption, ink, time.view());
            }
            else
            {
                ModuleCard::emptyPlace(dl, ctx, r, tk::radiusS);
                dl.text(r.x + r.w / 2, CapMid {mid}, Align::Centre, TextStyleId::Label, p.text3, n.view());
            }
            if (focus_ == kHotCue0 + i)
                draw::focusRing(dl, p, r, tk::radiusS);
        }
    }

    ScreenHost* host_;
    DeckKnobs knobs_;
    mutable DeckWave wave_;
    DeckPadCard pad_;
    int focus_ = kPlayKey;
    bool cues_ = false, hotHeld_ = false;
    bool cueHeld_ = false; // CUE is pressed here
    mutable Shown shown_ {};
};

std::unique_ptr<Widget> makeDeckPanel(const ScreenSpec&, const BodyArgs& a) { return std::make_unique<DeckPanel>(a); }
} // namespace

void registerDeck(ScreenRegistry& screens, BodyRegistry& bodies)
{
    bodies.add("DeckPanel", &makeDeckPanel);
    screens.add(ScreenSpec {.id = kDeckScreen,
                            .title = "DECK",
                            .parent = "track.menu",
                            .body = BodyTemplate::Full,
                            .contextBar = ContextBarKind::TrackContext,
                            .rail = {},
                            .bodyComponent = "DeckPanel",
                            .strip = DeckKnobs::kStrip});
}
} // namespace gui::screens
