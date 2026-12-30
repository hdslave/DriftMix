// MIXER > CUE. Taps choose headphone sources only. The performance pads keep playing normally.
#include "gui/core/Layout.h"
#include "gui/core/Touch.h"
#include "gui/screens/Screens.h"
#include "gui/screens/TrackInfo.h"
#include "gui/screens/mixer/MasterMeterParts.h"
#include "gui/screens/mixer/MixerView.h"
#include "gui/theme/Draw.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/Meter.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace gui::screens
{
namespace
{
constexpr RectF kPanel {1024, layout::contentTop, 240, 400};
constexpr RectF kClear {kPanel.x, 564, kPanel.w, 68};
constexpr float kCentre = kPanel.x + kPanel.w / 2;
constexpr int kClearKey = base::kDecks + 1;
constexpr int kLinkKey = kClearKey + static_cast<int>(base::CueInput::Link);
constexpr int kSendKey = kClearKey + static_cast<int>(base::CueInput::LinkSend);
constexpr std::array<std::string_view, 6> kInputLabels{"", "IN 1", "IN 2", "IN 1-2", "LINK CUE", ""};

constexpr RectF kBlend{32, 346, 704, 136}, kSplit{764, 346, 228, 136};
constexpr RectF kBrowse{724, 490, 268, 66};
constexpr int kBrowseKey = kSendKey + 1;
constexpr RectF pad(int track) noexcept
{
    return {16 + 252 * static_cast<float>(track - 1), 207, 240, 125};
}

constexpr RectF inputKey(int column) noexcept
{
    return {16 + 201 * static_cast<float>(column), kClear.y, 189, kClear.h};
}

class CueBody final : public Widget
{
public:
    explicit CueBody(const BodyArgs& a) : host_(a.host) {}
    RectF bounds() const noexcept override { return layout::bodyRects(BodyTemplate::Full).content; }

    void build(DrawList& dl, const UiContext& ctx) const override
    {
        if (host_ == nullptr)
            return;
        const auto& view = mixer();
        drawn_ = view.cue;
        linkAvailable_ = view.linkAvailable;
        sendAvailable_ = view.sendAvailable;
        linkState_ = view.linkState;
        linkSource_ = view.linkSource;
        if (drawn_.blend <= 100)
            savedBlend_ = drawn_.blend;
        for (int t = 1; t <= base::kDecks; ++t)
            drawPad(dl, ctx, t, (drawn_.pads & (1u << (t - 1))) != 0);
        const auto& p = ctx.palette;
        dl.text(24, 174, Align::Left, TextStyleId::BodyStrong, p.text1, "HEADPHONE CUE    /    PRE-FADER");
        const bool linked = drawn_.input == base::CueInput::Link;
        FixedText<40> preview;
        std::string_view info = drawn_.active() ? "CLEAR TO MONITOR MASTER" : "MONITORING MASTER";
        const bool sending = drawn_.input == base::CueInput::LinkSend;
        if (linked || sending)
        {
            using State = base::LinkState;
            switch (linkState_)
            {
            case State::Off:
            case State::Waiting:
                info = sending ? "WAITING FOR LINK MIXER" : "WAITING FOR LINK PLAYER";
                break;
            case State::Ready:
                info = sending ? "SEND READY / BROWSE TRACKS" : "LINK READY / TOUCH WAVEFORM";
                break;
            case State::Preview:
                preview.format("%s %d / PREVIEW",
                               sending             ? "SENDING AS PLAYER"
                               : linkSource_ >= 17 ? "COMPUTER"
                                                   : "PLAYER",
                               linkSource_);
                info = preview.view();
                break;
            case State::MixerPresent:
                info = "ANOTHER MIXER ON LINK";
                break;
            case State::NoSlot:
                info = "NO FREE LINK PLAYER";
                break;
            case State::Negotiating:
                info = "WAITING FOR MIXER CLOCK";
                break;
            case State::MixerOff:
                info = "ENABLE LINK CUE ON MIXER";
                break;
            case State::Unavailable:
                info = "LINK CUE UNAVAILABLE";
                break;
            }
        }
        const bool warn = linkState_ == base::LinkState::MixerPresent || linkState_ == base::LinkState::Unavailable ||
                          linkState_ == base::LinkState::NoSlot;
        dl.text(992, 174, Align::Right, TextStyleId::Label,
                warn                  ? p.warn
                : (linked || sending) ? p.accent
                                      : p.text2,
                info);
        const bool split = drawn_.blend == base::CueSelection::kSplit;
        const int blend = split ? savedBlend_ : drawn_.blend;
        dl.fill(kBlend, p.surface1, 6);
        dl.text(52, 381, Align::Left, TextStyleId::Label, p.text1, "CUE");
        dl.text(716, 381, Align::Right, TextStyleId::Label, p.text1, "MASTER");
        FixedText<40> value;
        value.format("%d / %d", 100 - blend, blend);
        dl.text(384, 381, Align::Centre, TextStyleId::Label, p.text2, split ? "CUE L    MASTER R" : value.view());
        dl.fill({60, 428, 648, 8}, p.surface3, 4);
        dl.fill({48 + 6.48f * static_cast<float>(blend), 409, 24, 46}, split ? p.text3 : p.accent, 4);
        Button::draw(dl, ctx, kSplit, {"SPLIT", split ? ButtonStyle::Primary : ButtonStyle::Plain});
        const std::string_view tip =
            sending ? "BROWSE sends previews to the linked mixer's headphones"
            : linked ? "Touch a waveform on the linked player to hear it in these headphones"
                     : "LINK CUE listens to a player.   LINK SEND previews on a linked mixer.";
        dl.text(32, CapMid{523}, Align::Left, TextStyleId::BodyStrong, p.text2, tip);
        if (sending)
            Button::draw(dl, ctx, kBrowse, {"BROWSE", ButtonStyle::Primary, false, held_ == kBrowseKey});
        Button::draw(dl, ctx, inputKey(0),
                     {"LINK CUE", linked ? ButtonStyle::Primary : ButtonStyle::Plain, ! linked && ! linkAvailable_,
                      held_ == kLinkKey});
        Button::draw(dl, ctx, inputKey(1),
                     {"LINK SEND", sending ? ButtonStyle::Primary : ButtonStyle::Plain, ! sending && ! sendAvailable_,
                      held_ == kSendKey});
        for (int i = 1; i <= 3; ++i)
        {
            const bool on = drawn_.input == static_cast<base::CueInput>(i);
            Button::draw(dl, ctx, inputKey(i + 1),
                         {kInputLabels[static_cast<std::size_t>(i)], on ? ButtonStyle::Primary : ButtonStyle::Plain,
                          false, held_ == kClearKey + i});
        }
        drawPhones(dl, ctx);
        Button::draw(dl, ctx, kClear, {"CLEAR CUE", ButtonStyle::Plain, ! drawn_.active(), held_ == kClearKey});
    }

    bool dirty(double nowMs) const override
    {
        if (host_ == nullptr)
            return false;
        const auto& f = host_->feeds();
        const auto& view = mixer();
        return drawn_ != view.cue || sendAvailable_ != view.sendAvailable || linkAvailable_ != view.linkAvailable ||
               linkState_ != view.linkState || linkSource_ != view.linkSource || available_ != f.phonesAvailable() ||
               (available_ && redraw_.dirty(f.phones(), nowMs));
    }

    bool handle(const hal::ControlEvent& e, UiContext& ctx) override
    {
        if (host_ == nullptr)
            return false;
        if (e.control == hal::Control::Selector && e.kind == hal::ControlEvent::Kind::Turn)
        {
            blendTo(savedBlend_ + e.value);
            return true;
        }
        if (! touch::isTouch(e))
            return false;
        if (e.value == touch::kDown)
        {
            held_ = 0;
            dragging_ = contains(kBlend, touch::x(e), touch::y(e));
            if (contains(kSplit, touch::x(e), touch::y(e)))
            {
                host_->command({"mixer.cueBlend", selection().blend == base::CueSelection::kSplit ?
                                    savedBlend_ : base::CueSelection::kSplit});
                return true;
            }
        }
        if (dragging_)
        {
            if (e.value == touch::kUp)
                dragging_ = false;
            else
                blendTo(static_cast<int>(std::lround((touch::x(e) - 60) / 6.48f)));
            return true;
        }
        const int key = hit(touch::x(e), touch::y(e));
        if (e.value == touch::kDown)
        {
            held_ = ctx.touchOnRelease ? key : 0;
            if (! ctx.touchOnRelease)
                activate(key);
        }
        else if (held_ != 0)
        {
            if (e.value == touch::kUp && key == held_)
                activate(key);
            if (e.value == touch::kUp || key != held_)
                held_ = 0;
        }
        return true;
    }

private:
    const MixerView& mixer() const
    {
        static constexpr MixerView empty;
        const auto* view = host_->viewAs<MixerView>("mixer");
        return view != nullptr ? *view : empty;
    }

    base::CueSelection selection() const { return mixer().cue; }

    int hit(float x, float y) const
    {
        if (contains(kBrowse, x, y))
            return kBrowseKey;
        if (contains(kClear, x, y))
            return kClearKey;
        if (contains(inputKey(0), x, y))
            return kLinkKey;
        if (contains(inputKey(1), x, y))
            return kSendKey;
        for (int i = 1; i <= 3; ++i)
            if (contains(inputKey(i + 1), x, y))
                return kClearKey + i;
        for (int t = 1; t <= base::kDecks; ++t)
            if (contains(pad(host_->state().deckOrder.slotOf(t)), x, y))
                return t;
        return 0;
    }

    void activate(int key)
    {
        if (key == 0)
            return;
        auto cue = selection();
        if (key == kBrowseKey)
        {
            if (cue.input == base::CueInput::LinkSend)
                host_->open("track.browse");
            return;
        }
        if (key == kLinkKey && cue.input != base::CueInput::Link && ! mixer().linkAvailable)
        {
            host_->showToast("LINK CUE needs MIDI service and a headphones output");
            return;
        }
        if (key == kSendKey && cue.input != base::CueInput::LinkSend && ! mixer().sendAvailable)
        {
            host_->showToast("LINK SEND needs MIDI service and browser previews");
            return;
        }
        if (key == kClearKey)
        {
            if (! cue.active())
                return;
            cue = {};
        }
        else if (key > kClearKey)
        {
            const auto input = static_cast<base::CueInput>(key - kClearKey);
            cue.input = cue.input == input ? base::CueInput::Off : input;
        }
        else
        {
            // A cued pad can always be removed, even after changing its track type.
            const auto bit = static_cast<std::uint16_t>(1u << (key - 1));
            if ((cue.pads & bit) == 0 && midiMixed(*host_, key))
                return;
            cue.pads ^= bit;
        }
        host_->command({"mixer.setCue", cue.pads, static_cast<int>(cue.input)});
    }

    void drawPad(DrawList& dl, const UiContext& ctx, int t, bool on) const
    {
        const auto& p = ctx.palette;
        const auto r = pad(host_->state().deckOrder.slotOf(t));
        const auto& track = host_->state().tracks[static_cast<std::size_t>(t - 1)];
        const bool midi = midiMixed(*host_, t);
        const bool dim = ! on && (! track.hasContent || midi);
        const auto ink = theme::trackColour(p, padColour(*host_, t), dim);
        const auto face = on ? theme::withOpacity(theme::mix(p.surface2, ink, 0.22f), metering::fadeOf(p)) : p.surface2;
        draw::controlFace(dl, p, r, held_ == t ? p.surface3 : face, tokens::radiusS);
        if (on)
            dl.stroke({r.x + 1.6f, r.y + 1.6f, r.w - 3.2f, r.h - 3.2f}, ink, 3.2f, tokens::radiusS);
        char id[8];
        std::snprintf(id, sizeof id, "%d", t);
        const RectF chip {r.x + 14, r.y + 10, 48, 32};
        dl.fill(chip, ink, tokens::radiusXs);
        draw::classicTrackNumber(dl, chip, theme::trackLabelInk(p, dim), id);
        const float cy = chip.y + chip.h / 2;
        dl.text(chip.right() + 12, CapMid{cy}, Align::Left, TextStyleId::Label,
                dim ? p.text3 : p.text2, midi ? "MIDI ONLY" : track.typeBadge);
        if (on)
        {
            dl.fill({r.right() - 68, chip.y, 54, chip.h}, ink, tokens::radiusXs);
            dl.text(r.right() - 41, CapMid{cy}, Align::Centre, TextStyleId::BodyStrong, theme::trackLabelInk(p), "CUE");
        }
        const auto name = ! track.name.empty() ? track.name : track.pluginName;
        TrackTile::drawName(dl, ctx, r.x + 14, r.y + 67, r.w - 28, TextStyleId::Title, dim ? p.text3 : p.text1,
                            name.empty() ? "EMPTY" : name);
    }

    void drawPhones(DrawList& dl, const UiContext& ctx) const
    {
        const auto& p = ctx.palette;
        const auto& f = host_->feeds();
        available_ = f.phonesAvailable();
        // EngineFeeds::phones() falls back to MAIN on desktop. Never label that signal as the cue mix.
        const auto m = available_ ? Meter::bus("phones", &f, nullptr, ctx.nowMs) : MeterModel{};
        redraw_.record(m);
        draw::plotPanel(dl, p, kPanel, tokens::radiusM);
        dl.text(kCentre, CapMid{178}, Align::Centre, TextStyleId::BodyStrong, p.text1, "HEADPHONES");
        char status[32];
        const int count = std::popcount(drawn_.pads);
        const auto input = kInputLabels[static_cast<std::size_t>(drawn_.input)];
        std::string_view source = input.empty() ? "MASTER" : input;
        if (count > 0)
        {
            std::snprintf(status, sizeof status, "%d DECK%s%s%s", count, count == 1 ? "" : "S",
                          input.empty() ? " / PFL" : " + ", input.data());
            source = status;
        }
        dl.text(kCentre, CapMid{207}, Align::Centre, TextStyleId::Label, available_ ? p.text2 : p.warn,
                available_ ? source : "NO PHONES OUTPUT");
        constexpr float top = 266, bottom = 534;
        const auto y = [](float db) { return meterY(db, top, bottom); };
        const auto& inks = metering::meterInks(p);
        using Stop = MasterMeterRamp::Stop;
        ramp_.set(std::array {Stop {0, inks.meterHigh}, Stop {0.06f, inks.meterHigh},
                              Stop {0.17f, inks.meterMid}, Stop {0.35f, inks.meterLow}, Stop {1, inks.meterLow}});
        dl.text(kCentre, CapMid{242}, Align::Centre, TextStyleId::Caption, p.text3, "dBFS");
        for (int db : {0, -6, -12, -18, -24, -30, -40, -50})
        {
            char label[8];
            std::snprintf(label, sizeof label, "%d", db);
            dl.text(kCentre, CapMid{y(static_cast<float>(db))}, Align::Centre, TextStyleId::Label,
                    db == 0 ? p.text1 : p.text2, label);
        }
        for (int ch = 0; ch < 2; ++ch)
        {
            const float cx = kCentre + (ch == 0 ? -73 : 73);
            const RectF lane {cx - 31, top, 62, bottom - top};
            dl.fill(lane, metering::laneInk(p));
            metering::litColumn(dl, metering::pixelOf(ctx), lane, y(m.db[ch]), ramp_, metering::fadeOf(p));
            if (m.peakDb[ch] > -50)
                dl.fill({lane.x, y(m.peakDb[ch]), lane.w, 2}, p.text1);
            if (m.clip[ch])
                dl.fill({lane.x, top, lane.w, 5}, p.rec);
            dl.text(cx - 29, CapMid{242}, Align::Centre, TextStyleId::Label, p.text2, ch == 0 ? "L" : "R");
            Meter::peakReadout(dl, ctx, cx + 10, 242, 52, m.peakDb[ch], false);
        }
    }

    ScreenHost* host_;
    int held_ = 0;
    void blendTo(int percent)
    {
        savedBlend_ = std::clamp(percent, 0, 100);
        host_->command({"mixer.cueBlend", savedBlend_});
    }
    bool dragging_ = false;
    mutable int savedBlend_ = 0;
    mutable base::CueSelection drawn_ {};
    mutable bool available_ = false, linkAvailable_ = false, sendAvailable_ = false;
    mutable base::LinkState linkState_ = base::LinkState::Off;
    mutable int linkSource_ = 0;
    mutable MeterRedraw redraw_;
    mutable MasterMeterRamp ramp_;
};

std::unique_ptr<Widget> makeCue(const ScreenSpec&, const BodyArgs& a)
{
    return std::make_unique<CueBody>(a);
}
} // namespace

void registerCue(ScreenRegistry& screens, BodyRegistry& bodies)
{
    bodies.add("CuePads", &makeCue);
    screens.add(ScreenSpec {.id = "mixer.cue",
                            .title = "HP / LINK CUE",
                            .parent = "mixer",
                            .body = BodyTemplate::Full,
                            .contextBar = ContextBarKind::Menu,
                            .rail = {},
                            .bodyComponent = "CuePads",
                            .strip = {"CUE", {"", "", "", "project.headphoneVolume"}}});
}
} // namespace gui::screens
