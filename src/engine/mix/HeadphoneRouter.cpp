#include "engine/mix/HeadphoneRouter.h"

#include "base/Limits.h"
#include "dsp/GainLaw.h"
#include "engine/mix/RouterKernels.h"
#include "engine/mix/StripKernels.h"

#include <bit>
#include <cstring>

namespace engine::mix
{
namespace
{
constexpr int kN = kBlockFrames;
constexpr int kGate = HeadphoneRouter::kGateFrames;
constexpr int kMasterSource = 3 * kRouterPairs; // after the pairs and the mono channels

float levelGain(int index) noexcept
{
    index = index < 0 ? 0 : (index > 127 ? 127 : index);
    return dsp::GainLaw::gain(index) * 0.5f; // MIX-041: the fader law × 0.5 (127 = unity)
}

// The selector input of a cue (research SOURCE_PAIRS with router +0x98 = 1: CueMaster and Cue12 are both in2/3).
int sourceOf(Cue c) noexcept
{
    const int i = static_cast<int>(c);
    return i <= static_cast<int>(Cue::Out12) ? 0 : (i <= static_cast<int>(Cue::Out78) ? i - 1 : 4 + i - 5);
}

void addPair(float* l, float* r, const float* left, const float* right, const float* gain) noexcept
{
    if (left == nullptr || right == nullptr)
        return;
    if (gain != nullptr)
    {
        routing::addGain(l, left, gain, kN);
        routing::addGain(r, right, gain, kN);
    }
    else
    {
        routing::add(l, left, kN);
        routing::add(r, right, kN);
    }
}

void addMonitors(float* l, float* r, const MonitorBuses& mon, const float* gain) noexcept
{
    addPair(l, r, mon.auxL, mon.auxR, gain);
    addPair(l, r, mon.inputL, mon.inputR, gain);
}
} // namespace

// ---- Gate: fx_processors.MuteSmoother (N = 44) ----

void HeadphoneRouter::Gate::reset(bool muted) noexcept
{
    muted_ = muted;
    rem_ = 0;
    state_ = muted ? 2 : 0;
    g_ = muted ? 0.0f : 1.0f;
    step_ = muted ? kInv : -kInv;
}

void HeadphoneRouter::Gate::set(bool muted) noexcept
{
    if (muted_ == muted)
        return;
    step_ = muted ? -kInv : kInv;
    muted_ = muted;
    rem_ = kGate - rem_;
    state_ = 1;
}

HeadphoneRouter::Gate::Kind HeadphoneRouter::Gate::fill(float* out, int n) noexcept
{
    if (state_ == 0)
        return Kind::Open;
    if (state_ == 2)
        return Kind::Closed;
    const int total = n;
    int i = 0;
    for (;;)
    {
        if (n == 0)
            return Kind::Buffer;
        if (state_ != 1) // closed after a fade-out that ended in this block
        {
            for (int k = 0; k < n; ++k)
                out[i + k] = 0.0f;
            return Kind::Buffer;
        }
        float g = g_;
        if (n <= rem_)
        {
            for (int k = 0; k < n; ++k)
            {
                out[i + k] = g;
                g = g + step_;
            }
            g_ = g;
            rem_ -= n;
            return Kind::Buffer;
        }
        for (int k = 0; k < rem_; ++k)
        {
            out[i + k] = g;
            g = g + step_;
        }
        i += rem_;
        if (! muted_)
            break;
        n -= rem_;
        state_ = 2;
        rem_ = 0;
        g_ = 0.0f;
    }
    state_ = 0; // open: the rest of the block at gain 1 (the reference leaves those samples untouched)
    rem_ = 0;
    g_ = 1.0f;
    for (; i < total; ++i)
        out[i] = 1.0f;
    return Kind::Buffer;
}

// ---- HeadphoneRouter ----

HeadphoneRouter::HeadphoneRouter() noexcept
{
    (void) dsp::GainLaw::gain(0); // the lazy table, here (message thread)
    level_.reset(levelGain(100));
    gate_.reset(true);
    masterMix_.reset(0.0f);
    splitMix_.reset(0.0f);
    for (auto& gain : inputGains_)
        gain.reset(0.0f);
    for (auto& gain : padGains_)
        gain.reset(0.0f);
}

void HeadphoneRouter::prepare(double rate) noexcept
{
    link_.prepare(rate);
    active_ = pending_ = effectiveCue(requested_, mode_);
    curSrc_ = tgtSrc_ = source(active_);
    sel_.reset(1.0f);
    gate_.reset(active_ == Cue::Master || curSrc_ == kMasterSource);
    level_.reset(level_.target());
    normalGain_.reset(cue_.active() ? 0.0f : 1.0f);
    masterMix_.reset(masterMix_.target());
    splitMix_.reset(splitMix_.target());
    capture_ = cue_.pads;
    for (auto& gain : inputGains_)
        gain.reset(gain.target());
    for (auto& gain : padGains_)
        gain.reset(gain.target());
}

void HeadphoneRouter::setCue(int cueIndex) noexcept
{
    if (cueIndex < 0 || cueIndex >= kCues)
        cueIndex = 0;
    requested_ = static_cast<Cue>(cueIndex);
    retarget(effectiveCue(requested_, mode_));
}

void HeadphoneRouter::setMode(AssignMode m) noexcept
{
    const bool master = active_ == Cue::Master || curSrc_ == kMasterSource;
    mode_ = m;
    retarget(effectiveCue(requested_, mode_));
    if (master && requested_ == Cue::Master) // the same mix from its other input
    {
        curSrc_ = tgtSrc_;
        active_ = pending_;
    }
}

void HeadphoneRouter::setLevel(float index) noexcept
{
    const int i = static_cast<int>(index < 0.0f ? index - 0.5f : index + 0.5f);
    level_.setTarget(levelGain(i), 0);
}

std::uint16_t HeadphoneRouter::beginCue(base::CueSelection cue) noexcept
{
    // LINK SEND is a remote audition destination, not a local PFL source.
    if (cue.input == base::CueInput::LinkSend)
        cue.input = base::CueInput::Off;
    cue.pads &= base::kDeckMask;
    if (cue != cue_)
    {
        // Retarget every moving gain from the same frame, even when only one button changed.
        // Otherwise the pad and the copy of it in MASTER can finish their crossfade at different times.
        const auto fade = [](routing::SelectorFade& gain, bool on) {
            if (! gain.idle())
                gain.reset(gain.current());
            gain.setTarget(on ? 1.0f : 0.0f);
        };
        fade(normalGain_, ! cue.active());
        const bool split = cue.blend == base::CueSelection::kSplit;
        masterMix_.setTarget(cue.active() && ! split && cue.blend <= 100 ?
                                 static_cast<float>(cue.blend) * 0.01f : 0.0f);
        splitMix_.setTarget(cue.active() && split ? 1.0f : 0.0f);
        for (std::size_t i = 0; i < inputGains_.size(); ++i)
            fade(inputGains_[i], i != 0 && i == static_cast<std::size_t>(cue.input));
        capture_ |= cue.pads;
        for (unsigned remaining = capture_; remaining != 0; remaining &= remaining - 1)
        {
            const auto t = static_cast<unsigned>(std::countr_zero(remaining));
            fade(padGains_[t], (cue.pads & (1u << t)) != 0);
        }
        cue_ = cue;
    }
    return capture_;
}

void HeadphoneRouter::mixCue(const MonitorBuses& mon, float* l, float* r) noexcept
{
    // The normal selector already carries the click and preview. Add only their complementary gain.
    const bool switching = ! normalGain_.idle();
    if (switching)
    {
        // The scene bus can itself carry a failed input monitor. Isolate it before adding live sources.
        kernels::clearNonFinite(l, r);
        normalGain_.fill(selGain_, kN);
        routing::multiply(l, selGain_, kN);
        routing::multiply(r, selGain_, kN);
        for (float& g : selGain_)
            g = 1.0f - g;
    }
    addPair(l, r, mon.auxL, mon.auxR, switching ? selGain_ : nullptr);

    // A line selection replaces the sampler monitor in PHONES. Every fade advances even with a missing input.
    const float* const sources[][2] = {{mon.inputL, mon.inputR}, {mon.lineL, mon.lineL},
                                      {mon.lineR, mon.lineR}, {mon.lineL, mon.lineR}};
    for (std::size_t i = 0; i < inputGains_.size(); ++i)
    {
        auto& gain = inputGains_[i];
        const bool ramp = ! gain.idle();
        if (! ramp && gain.target() == 0.0f)
            continue;
        if (ramp)
            gain.fill(selGain_, kN);
        const auto* left = sources[i][0];
        const auto* right = sources[i][1];
        if (left != nullptr && right != nullptr)
            routing::addCueInput(l, r, left, right, ramp ? selGain_ : nullptr);
    }

    for (unsigned remaining = capture_; remaining != 0; remaining &= remaining - 1)
    {
        const auto t = static_cast<unsigned>(std::countr_zero(remaining));
        auto& gain = padGains_[t];
        const bool ramp = ! gain.idle();
        const bool valid = (mon.pads.valid & (1u << t)) != 0;
        if (ramp)
            gain.fill(valid ? selGain_ : nullptr, kN);
        if (valid)
            addPair(l, r, mon.pads.track[t].l, mon.pads.track[t].r, ramp ? selGain_ : nullptr);
        if (gain.idle() && gain.target() == 0.0f)
            capture_ = static_cast<std::uint16_t>(capture_ & ~(1u << t));
    }
}

int HeadphoneRouter::source(Cue c) const noexcept
{
    return requested_ == Cue::Master && mode_ != AssignMode::MasterPlus6 ? kMasterSource : sourceOf(c);
}

void HeadphoneRouter::retarget(Cue c) noexcept
{
    pending_ = c; // the selection (research setHeadphoneSource stores the target; process() fades)
    tgtSrc_ = source(c);
    if (tgtSrc_ == curSrc_)
        active_ = c; // the same selector input (MASTER / OUT 1-2, or a re-selection)
}

void HeadphoneRouter::process(const OutputBuffers& out, const float* const* master, const MonitorBuses& mon, float* l,
                              float* r) noexcept
{
    // 0. the selector (research Selector.process): fade the old input out, switch in the first block that starts
    //    with the fade-out over and fade the new one in; a re-selection during the fade-out: see the header (F209).
    if (curSrc_ != tgtSrc_)
    {
        sel_.setTarget(0.0f);
        if (sel_.idle())
        {
            curSrc_ = tgtSrc_;
            active_ = pending_;
            sel_.setTarget(1.0f);
        }
    }
    else if (! quirk_ && sel_.target() == 0.0f)
        sel_.setTarget(1.0f);

    // 1. the selected source (one pair, or one channel duplicated), × the selector fade.
    const float* sl = nullptr;
    const float* sr = nullptr;
    if (curSrc_ == kMasterSource)
    {
        sl = master != nullptr ? master[0] : out.channel(0);
        sr = master != nullptr ? master[1] : out.channel(1);
    }
    else if (curSrc_ < kRouterPairs)
    {
        sl = out.channel(2 * curSrc_);
        sr = out.channel(2 * curSrc_ + 1);
    }
    else
        sl = sr = out.channel(curSrc_ - kRouterPairs);
    // Keep advancing scene changes under CUE, but skip copying and gating discarded audio.
    const bool cueOnly = cue_.active() && normalGain_.idle();
    const bool ramp = ! sel_.idle();
    if (ramp)
        sel_.fill(! cueOnly && sl != nullptr && sr != nullptr ? selGain_ : nullptr, kN);
    if (cueOnly || sl == nullptr || sr == nullptr || (! ramp && sel_.current() == 0.0f))
    {
        std::memset(l, 0, sizeof(float) * kN);
        std::memset(r, 0, sizeof(float) * kN);
    }
    else if (! ramp) // idle at 1
    {
        std::memcpy(l, sl, sizeof(float) * kN);
        std::memcpy(r, sr, sizeof(float) * kN);
    }
    else
    {
        routing::copyGain(l, sl, selGain_, kN);
        routing::copyGain(r, sr, selGain_, kN);
    }

    // 2. the monitor buses at unity, behind the 44-sample gates (closed while the cue is MASTER, which carries them).
    gate_.set((quirk_ ? pending_ : active_) == Cue::Master || (quirk_ ? tgtSrc_ : curSrc_) == kMasterSource);
    const auto kind = gate_.fill(gateGain_, kN);
    if (! cueOnly && kind != Gate::Kind::Closed)
        addMonitors(l, r, mon, kind == Gate::Kind::Buffer ? gateGain_ : nullptr);

    if (cueOnly || ! normalGain_.idle())
        mixCue(mon, l, r);

    link_.mix(l, r, cue_.input == base::CueInput::Link);

    // The headphone blend never changes a physical deck output or the network master.
    // Fade the split matrix on entry and exit as well as when moving the blend control.
    if (master != nullptr && master[0] && master[1] &&
        (! masterMix_.idle() || ! splitMix_.idle() || masterMix_.current() != 0 || splitMix_.current() != 0))
    {
        masterMix_.fill(selGain_, kN);
        splitMix_.fill(gateGain_, kN);
        for (int i = 0; i < kN; ++i)
        {
            const float ml = master[0][i], mr = master[1][i];
            const float mono = (l[i] + r[i]) * 0.5f;
            const float dry = 1.0f - selGain_[i] - gateGain_[i];
            l[i] = dry * l[i] + selGain_[i] * ml + gateGain_[i] * mono;
            r[i] = dry * r[i] + selGain_[i] * mr + gateGain_[i] * (ml + mr) * 0.5f;
        }
    }

    // 2b. what only the headphones play (the headphone preview), whatever the cue.
    addPair(l, r, mon.phonesL, mon.phonesR, nullptr);

    // 3. the HEADPHONES level (100-sample ramp).
    if (level_.idle())
    {
        const float v = level_.current();
        if (v != 1.0f)
        {
            routing::copyScale(l, l, v, kN);
            routing::copyScale(r, r, v, kN);
        }
    }
    else
    {
        level_.fill(levelGain_, kN);
        routing::multiply(l, levelGain_, kN);
        routing::multiply(r, levelGain_, kN);
    }
}
} // namespace engine::mix
