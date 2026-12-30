#include "engine/mix/Xfader.h"
#include "base/Crossfade.h"
#include "engine/ExchangeBits.h"
#include "engine/mix/RouterKernels.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace engine::mix
{
namespace
{
constexpr float kHalfPi = 1.57079632679f;
constexpr float kHpFadeStep = 1.0f / static_cast<float>(kXfadeHpFadeBlocks);
float clamp01(float v) noexcept
{
    return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
}
} // namespace

float xfadeHpHz(float knob) noexcept
{
    if (! (knob >= 1.0f))
        return 0.0f;
    const float f = std::min(knob, 100.0f);
    return kXfadeHpMinHz * std::pow(kXfadeHpMaxHz / kXfadeHpMinHz, (f - 1.0f) / 99.0f);
}

void Xfader::prepare(double sampleRate) noexcept
{
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0; // lint-ok: a fallback rate
    for (auto& g : groups_)
        g.fill(kXfadeDefaultB);
    tracks_ = {}; // untouched until engaged (gain = 1); then one block's ramp to the groups' gains
    for (int i = 0; i < 2; ++i)
        updateHp(i);
    setPos(pos_);
    engaged_ = false;
}

void Xfader::setGroups(int scene, int pattern, std::uint16_t groupB) noexcept
{
    groups_[static_cast<std::size_t>(scene & (base::kScenes - 1))]
           [static_cast<std::size_t>(pattern & (base::kPatterns - 1))] = groupB;
}

void Xfader::exchangeTracks(int scene, int a, int b, bool live) noexcept
{
    a &= kTracks - 1;
    b &= kTracks - 1;
    for (auto& g : groups_[static_cast<std::size_t>(scene & (base::kScenes - 1))])
        g = exchangeBits(g, a, b);
    if (! live || a == b)
        return;
    groupB_ = exchangeBits(groupB_, a, b);
    std::swap(tracks_[static_cast<std::size_t>(a)], tracks_[static_cast<std::size_t>(b)]);
}

float xfadeResQ(float knob) noexcept
{
    const float k = std::isfinite(knob) ? std::clamp(knob, 0.0f, 100.0f) : 0.0f;
    constexpr float kButterworth = 0.70710678f;
    return kButterworth * std::pow(kXfadeMaxQ / kButterworth, k / 100.0f);
}

void Xfader::updateHp(int group) noexcept
{
    if (hpHz_[group] > 0.0f)
        hp_[group] = highPass(hpHz_[group], resQ_[group], sampleRate_);
}

Xfader::Biquad Xfader::highPass(float hz, float res, double sampleRate) noexcept
{
    if (hz <= 0.0f)
        return {};
    // RBJ high-pass, Q from RES (1/√2 = Butterworth, no peak).
    const double w = 2.0 * 3.14159265358979 * std::min(static_cast<double>(hz), 0.45 * sampleRate) / sampleRate;
    const double cs = std::cos(w), alpha = std::sin(w) / (2.0 * static_cast<double>(res));
    const double a0 = 1.0 + alpha;
    Biquad q;
    q.b0 = static_cast<float>((1.0 + cs) / 2.0 / a0);
    q.b1 = static_cast<float>(-(1.0 + cs) / a0);
    q.b2 = q.b0;
    q.a1 = static_cast<float>(-2.0 * cs / a0);
    q.a2 = static_cast<float>((1.0 - alpha) / a0);
    return q;
}

void xfadeGains(float pos, float& a, float& b) noexcept
{
    const float p = clamp01(pos);
    a = p <= 0.5f ? 1.0f : (p >= 1.0f ? 0.0f : std::cos((p - 0.5f) * 2.0f * kHalfPi));
    b = p >= 0.5f ? 1.0f : (p <= 0.0f ? 0.0f : std::cos((0.5f - p) * 2.0f * kHalfPi));
}

void Xfader::setPos(float p) noexcept
{
    pos_ = clamp01(p);
    gainA_ = base::crossfadeGain(1.0f - pos_, curve_);
    gainB_ = base::crossfadeGain(pos_, curve_);
}

void Xfader::onField(XfField field, float value) noexcept
{
    switch (field)
    {
    case XfField::Pos:
        engaged_ = true;
        auto_ = false; // a hand on the fader takes over
        setPos(value);
        break;
    case XfField::HpA:
    case XfField::HpB:
    {
        const int g = field == XfField::HpA ? 0 : 1;
        hpKnob_[g] = std::isfinite(value) ? value : 0.0f;
        hpHz_[g] = xfadeHpHz(hpKnob_[g]);
        updateHp(g);
        break;
    }
    case XfField::ResA:
    case XfField::ResB:
    {
        const int g = field == XfField::ResA ? 0 : 1;
        resQ_[g] = xfadeResQ(value);
        updateHp(g);
        break;
    }
    case XfField::AutoLen:
        autoLen_ = std::clamp(static_cast<int>(std::lround(std::isfinite(value) ? value : 0.0f)), 0,
                              static_cast<int>(std::size(kXfadeAutoLengths)) - 1);
        break;
    case XfField::Auto:
        if (value >= 0.5f && enabled_) // OFF: no AUTO
        {
            engaged_ = true;
            auto_ = true;
            autoFrom_ = pos_;
            autoTo_ = pos_ < 0.5f ? 1.0f : 0.0f; // to the far side
            autoProgress_ = 0.0f;
        }
        else
            auto_ = false;
        break;
    case XfField::Strip:
        strip_ = value >= 0.5f;
        if (! strip_)
            stripTouch_ = false;
        break;
    case XfField::Engage:
        engaged_ = engaged_ || value >= 0.5f;
        break;
    case XfField::Enable: // OFF: untouched (the gains ramp back to 1, the high-passes fade out), AUTO and the strip stop
        enabled_ = value >= 0.5f;
        if (! enabled_)
        {
            auto_ = false;
            stripTouch_ = false;
        }
        break;
    case XfField::Curve:
        curve_ = value >= 1.5f ? 2 : value >= 0.5f ? 1 : 0;
        setPos(pos_);
        break;
    case XfField::Count:
        break;
    }
}

void Xfader::onStrip(int position, bool contact) noexcept
{
    stripTouch_ = contact;
    if (contact)
    {
        engaged_ = true;
        auto_ = false;
        setPos(static_cast<float>(position) / 127.0f);
    }
}

void Xfader::beginBlock(int scene, int pattern, const BlockContext& ctx, double patternQuarters) noexcept
{
    groupB_ = groups_[static_cast<std::size_t>(scene & (base::kScenes - 1))]
                     [static_cast<std::size_t>(pattern & (base::kPatterns - 1))];
    if (auto_)
        advanceAuto(ctx, patternQuarters);
    // A track that did not sound last block starts at its gain and in its high-pass (no ramp from an old one, and no old
    // ringing, when it comes in).
    for (int t = 0; t < base::kDecks; ++t)
    {
        auto& tr = tracks_[static_cast<std::size_t>(t)];
        if (! tr.processed)
        {
            tr.gain = gain(t);
            tr.wet = filters(t) ? 1.0f : 0.0f;
            tr.state = {};
        }
        tr.processed = false;
    }
}

void Xfader::advanceAuto(const BlockContext& ctx, double patternQuarters) noexcept
{
    // AUTO: the share of its length this block covers — the transport's quarters while it plays, else time.
    const double total = std::max(1e-6, patternQuarters * kXfadeAutoLengths[autoLen_]);
    const double quarters =
        ctx.playing ? ctx.ppqEnd - ctx.ppqStart
                    : static_cast<double>(kBlockFrames) * (ctx.bpm > 0.0 ? ctx.bpm : 120.0) / (60.0 * sampleRate_);
    autoProgress_ = static_cast<float>(std::min(1.0, static_cast<double>(autoProgress_) + quarters / total));
    const float p = autoFrom_ + (autoTo_ - autoFrom_) * autoProgress_;
    pos_ = clamp01(p);
    gainA_ = base::crossfadeGain(1.0f - pos_, curve_);
    gainB_ = base::crossfadeGain(pos_, curve_);
    if (autoProgress_ >= 1.0f)
    {
        auto_ = false;
        setPos(autoTo_);
    }
}

// The first half of a track's block: whether the crossfader touches it at all, and its group's high-pass when that
// runs or still fades out (the state cleared when it comes back on: no old ringing).
Xfader::Pass Xfader::begin(std::size_t t) noexcept
{
    auto& tr = tracks_[t];
    tr.processed = true; // per track: the parallel render writes its own tracks only
    if (bypassed(t))
        return {}; // untouched (gain stays 1: the first engaged block ramps from there)
    const int g = ((groupB_ >> t) & 1u) != 0 ? 1 : 0;
    if (active() && hpHz_[g] > 0.0f)
    {
        if (tr.wet == 0.0f)
            tr.state = {};
        tr.group = static_cast<std::uint8_t>(g); // another group's goes on from the state it finds
        return {true, &hp_[g], std::min(1.0f, tr.wet + kHpFadeStep)};
    }
    if (tr.wet == 0.0f)
        return {true, nullptr};
    return {true, &hp_[tr.group], std::max(0.0f, tr.wet - kHpFadeStep)};
}

// The high-pass over one track, cross-faded with the dry track while it comes on or goes off.
void Xfader::filter(const Pass& p, std::size_t t, float* l, float* r) noexcept
{
    auto& tr = tracks_[t];
    if (! fading(p, t))
    {
        xfk::vector::highPass(*p.hp, tr.state, l, r, kBlockFrames);
        return;
    }
    alignas(16) float dryL[kBlockFrames], dryR[kBlockFrames];
    std::memcpy(dryL, l, sizeof dryL);
    std::memcpy(dryR, r, sizeof dryR);
    xfk::vector::highPass(*p.hp, tr.state, l, r, kBlockFrames);
    const float step = (p.wet - tr.wet) / static_cast<float>(kBlockFrames);
    xfk::vector::ramp(tr.wet, step, l, r, kBlockFrames);
    xfk::vector::ramp(1.0f - tr.wet, -step, dryL, dryR, kBlockFrames);
    routing::add(l, dryL, kBlockFrames);
    routing::add(r, dryR, kBlockFrames);
    tr.wet = p.wet;
}

// The second half: the group's gain, ramped from the last block's over this one.
void Xfader::finish(std::size_t t, float* l, float* r) noexcept
{
    auto& tr = tracks_[t];
    const int g = ((groupB_ >> t) & 1u) != 0 ? 1 : 0;
    const float to = ! active() ? 1.0f : (g == 1 ? gainB_ : gainA_), from = tr.gain;
    tr.gain = to;
    if (from == 1.0f && to == 1.0f)
        return;
    xfk::vector::ramp(from, (to - from) / static_cast<float>(kBlockFrames), l, r, kBlockFrames);
}

void Xfader::process(int track, float* l, float* r) noexcept
{
    const auto t = static_cast<std::size_t>(track & (kTracks - 1));
    const Pass p = begin(t);
    if (! p.touched)
        return;
    if (p.hp != nullptr)
        filter(p, t, l, r);
    finish(t, l, r);
}

void Xfader::processPair(int trackA, float* la, float* ra, int trackB, float* lb, float* rb) noexcept
{
    const auto a = static_cast<std::size_t>(trackA & (kTracks - 1)), b = static_cast<std::size_t>(trackB & (kTracks - 1));
    const Pass pa = begin(a), pb = begin(b);
    if (pa.hp != nullptr && pb.hp != nullptr && a != b && ! fading(pa, a) && ! fading(pb, b))
        xfk::vector::highPassPair(*pa.hp, tracks_[a].state, la, ra, *pb.hp, tracks_[b].state, lb, rb, kBlockFrames);
    else
    {
        if (pa.hp != nullptr)
            filter(pa, a, la, ra);
        if (pb.hp != nullptr)
            filter(pb, b, lb, rb);
    }
    if (pa.touched)
        finish(a, la, ra);
    if (pb.touched)
        finish(b, lb, rb);
}
} // namespace engine::mix
